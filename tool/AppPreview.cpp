// MkUI window: preview rendering, picking and dragging.
#include "AppShared.h"
#include "Checks.h"

#include "mkui/Raster.h"

namespace mkui::tool {
void App::dropTextures(std::vector<SDL_Texture*>& list) {
    for (SDL_Texture* t : list)
        if (t) SDL_DestroyTexture(t);
    list.clear();
}

void App::uploadAtlases() {
    bool changed = false;
    for (size_t k = 0; k < 2; ++k)
        for (size_t page = 0; page < m_host.dirty[k].size(); ++page) {
            std::vector<SDL_Texture*>& textures = m_atlasTextures[k];
            if (textures.size() <= page) {
                textures.push_back(SDL_CreateTexture(m_renderer, SDL_PIXELFORMAT_RGBA32, SDL_TEXTUREACCESS_STATIC, kAtlasSize, kAtlasSize));
                SDL_SetTextureBlendMode(textures[page], SDL_BLENDMODE_BLEND);
                SDL_SetTextureScaleMode(textures[page], SDL_SCALEMODE_LINEAR);
            }
            DesignerHost::Region& d = m_host.dirty[k][page];
            if (!d.any()) continue;
            changed = true;
            const SDL_Rect r{d.x0, d.y0, d.x1 - d.x0, d.y1 - d.y0};
            const size_t first = (page * kAtlasSize + static_cast<size_t>(d.y0)) * kAtlasSize + static_cast<size_t>(d.x0);
            if (k == 1) SDL_UpdateTexture(textures[page], &r, &m_host.images[first * 4], kAtlasSize * 4);
            else { // the letters' distances turned into white with alpha (SDL_Renderer has no shader for them)
                static std::vector<u8> white;
                white.assign(static_cast<size_t>(r.w) * static_cast<size_t>(r.h) * 4, 255);
                for (size_t y = 0; y < static_cast<size_t>(r.h); ++y)
                    for (size_t x = 0; x < static_cast<size_t>(r.w); ++x) {
                        const float s = m_host.glyphs[first + y * kAtlasSize + x] / 255.0f;
                        white[(y * static_cast<size_t>(r.w) + x) * 4 + 3] = static_cast<u8>(std::clamp((s - 0.5f) * kGlyphRamp + 0.5f, 0.0f, 1.0f) * 255.0f + 0.5f);
                    }
                SDL_UpdateTexture(textures[page], &r, white.data(), r.w * 4);
            }
            d = {};
        }
    if (changed) ++m_atlasStamp;
}

// The camera looks along +z at a panel around the origin that would fill the preview if it stood straight
void App::placeInSpace(int width, int height) {
    const NodeBox board = m_ui->boxes(m_screen).empty() ? NodeBox{} : m_ui->boxes(m_screen).front();
    const float w = std::max(board.w, 1.0f), h = std::max(board.h, 1.0f), aspect = static_cast<float>(width) / static_cast<float>(std::max(height, 1));
    constexpr float kHalfView = 0.4142136f; // tan(22.5 degrees)
    const float away = std::max(h, w / aspect) * 0.5f / kHalfView * 1.15f, front = away * 0.05f, back = away * 4.0f;
    const float depth = back / (back - front);
    const float camera[16] = {1.0f / (kHalfView * aspect), 0, 0, 0, 0, 1.0f / kHalfView, 0, 0, 0, 0, depth, 1, 0, 0, away * depth - front * depth, away};
    m_ui->setCamera(camera);
    const float yaw = m_space.yaw * 0.017453293f, pitch = m_space.pitch * 0.017453293f;
    Panel p;
    p.unit = 1.0f;
    p.right[0] = std::cos(yaw), p.right[1] = 0.0f, p.right[2] = std::sin(yaw);
    p.up[0] = -std::sin(yaw) * std::sin(pitch), p.up[1] = std::cos(pitch), p.up[2] = std::cos(yaw) * std::sin(pitch);
    p.curve = m_space.curve > 0.5f ? w / (m_space.curve * 0.017453293f) : 0.0f;
    p.twoSided = true;
    m_ui->drawPanel(m_screen, p);
}

void App::drawPanels() {
    static PanelList list;
    for (const PanelDraw& p : m_ui->panels()) {
        tessellatePanel(p, list, 32.0f); // SDL stretches a texture over a triangle without perspective
        m_list.clear();
        for (const PanelVertex& v : list.vertices) {
            const float w = std::max(v.w, 1e-3f);
            m_list.vertices.push_back({(v.x / w * 0.5f + 0.5f) * static_cast<float>(m_targetW), (0.5f - v.y / w * 0.5f) * static_cast<float>(m_targetH), v.u, v.v, v.color});
        }
        m_list.indices = list.indices, m_list.commands = list.commands;
        drawList();
    }
}

void App::loadBackdrop() {
    if (m_backdrop.look >= 0.0 && m_time - m_backdrop.look < 0.5) return;
    m_backdrop.look = m_time;
    const std::filesystem::path path = backdropPath(m_project, m_file, m_everythingOn ? std::string() : m_valueSet);
    std::error_code ec;
    const auto time = path.empty() ? std::filesystem::file_time_type{} : std::filesystem::last_write_time(path, ec);
    const std::string key = path.empty() ? std::string() : utf8Of(path) + " " + std::to_string(static_cast<long long>(time.time_since_epoch().count()));
    if (key == m_backdrop.key) return;
    m_backdrop.key = key;
    if (m_backdrop.texture) SDL_DestroyTexture(m_backdrop.texture), m_backdrop.texture = nullptr;
    if (Canvas picture; !path.empty() && readPicture(path, picture)) m_backdrop.texture = textureOf(m_renderer, picture);
}

// A picture of another shape fills the preview and loses its edges
bool App::backdropPart(int width, int height, SDL_FRect& part) const {
    if (!m_backdrop.on || !m_backdrop.texture || width <= 0 || height <= 0) return false;
    const float w = static_cast<float>(m_backdrop.texture->w), h = static_cast<float>(m_backdrop.texture->h);
    const float k = std::min(w / static_cast<float>(width), h / static_cast<float>(height));
    part = {(w - static_cast<float>(width) * k) * 0.5f, (h - static_cast<float>(height) * k) * 0.5f, static_cast<float>(width) * k, static_cast<float>(height) * k};
    return true;
}

void App::renderPreview(int width, int height) {
    if (!m_target || m_targetW != width || m_targetH != height) {
        if (m_target) SDL_DestroyTexture(m_target);
        m_target = SDL_CreateTexture(m_renderer, SDL_PIXELFORMAT_RGBA32, SDL_TEXTUREACCESS_TARGET, width, height);
        SDL_SetTextureScaleMode(m_target, SDL_SCALEMODE_LINEAR);
        dropTextures(m_layers), dropTextures(m_shrunk);
        m_targetW = width, m_targetH = height;
    }
    const std::vector<Quad>& quads = m_ui->render();
    uploadAtlases();
    SDL_SetRenderTarget(m_renderer, m_target);
    SDL_SetRenderDrawColor(m_renderer, 38, 40, 46, 255); // stands in for the game behind the UI
    SDL_RenderClear(m_renderer);
    loadBackdrop();
    if (SDL_FRect part; backdropPart(width, height, part)) SDL_RenderTexture(m_renderer, m_backdrop.texture, &part, nullptr);
    SDL_SetRenderDrawBlendMode(m_renderer, SDL_BLENDMODE_BLEND);
    drawPanels();
    drawPreviewQuads(quads);
    SDL_SetRenderClipRect(m_renderer, nullptr);
    if (m_overdraw) { // every quad's box a little brighter than what is there
        SDL_SetRenderDrawColor(m_renderer, 20, 20, 26, 255);
        SDL_RenderClear(m_renderer);
        SDL_SetRenderDrawBlendMode(m_renderer, SDL_BLENDMODE_ADD);
        SDL_SetRenderDrawColor(m_renderer, 255, 120, 40, 36);
        for (const Quad& q : quads) {
            if ((q.flags & kQuadKinds) == kQuadMask) continue;
            const float x0 = std::max(q.rect[0], q.clip[0]), y0 = std::max(q.rect[1], q.clip[1]);
            const SDL_FRect box{x0, y0, std::min(q.rect[0] + q.rect[2], q.clip[2]) - x0, std::min(q.rect[1] + q.rect[3], q.clip[3]) - y0};
            if (box.w > 0.0f && box.h > 0.0f) SDL_RenderFillRect(m_renderer, &box);
        }
        SDL_SetRenderDrawBlendMode(m_renderer, SDL_BLENDMODE_BLEND);
    }
    SDL_SetRenderTarget(m_renderer, nullptr);
}

void App::drawPreviewQuads(const std::vector<Quad>& quads) {
    // Triangles know boxes, corners and sweeps; what is under a picture mask and brightened images are drawn by the CPU, in their place between the others
    const auto pictured = [&](const Quad& q) {
        if ((q.flags & kQuadKinds) == kQuadImage && (q.color1 & 0xFFFFFFu) && (q.color1 >> 24)) return true;
        u32 n = quadMask(q.flags);
        for (u32 depth = 0; n && n <= quads.size() && depth < kMaxMaskDepth; ++depth) {
            if ((quads[n - 1].flags & (3u << 4)) == kMaskPicture) return true;
            n = quadMask(quads[n - 1].flags);
        }
        return false;
    };
    const auto blurs = [](const Quad& q) { return (q.flags & kQuadKinds) == kQuadBackdrop || (q.flags & kQuadKinds) == kQuadLayer; };
    const size_t masks = static_cast<size_t>(std::find_if(quads.begin(), quads.end(), [](const Quad& q) { return (q.flags & kQuadKinds) != kQuadMask; }) - quads.begin());
    std::vector<Quad> part(quads.begin(), quads.begin() + static_cast<std::ptrdiff_t>(masks)); // the masks' numbers count from the front
    const auto triangles = [&](const Quad* first, size_t count, SDL_Texture* picture) {
        part.resize(masks);
        part.insert(part.end(), first, first + count);
        tessellate(part, m_list);
        drawList(picture);
    };
    size_t run = 0, depth = 0, blurred = 0;
    for (size_t i = masks; i < quads.size();) {
        const Quad& q = quads[i];
        if (!blurs(q)) {
            const bool masked = pictured(q);
            size_t end = i;
            while (end < quads.size() && !blurs(quads[end]) && pictured(quads[end]) == masked) ++end;
            if (masked) drawMaskedRun(quads, i, end, run++);
            else triangles(&quads[i], end - i, nullptr);
            i = end;
            continue;
        }
        ++i;
        SDL_SetRenderClipRect(m_renderer, nullptr);
        const bool layer = (q.flags & kQuadKinds) == kQuadLayer;
        if (layer && !(q.flags & kQuadLayerEnd)) {
            if (m_layers.size() <= depth) {
                m_layers.push_back(SDL_CreateTexture(m_renderer, SDL_PIXELFORMAT_RGBA32, SDL_TEXTUREACCESS_TARGET, m_targetW, m_targetH));
                SDL_SetTextureScaleMode(m_layers.back(), SDL_SCALEMODE_LINEAR);
            }
            SDL_SetRenderTarget(m_renderer, m_layers[depth++]);
            SDL_SetRenderDrawColor(m_renderer, 0, 0, 0, 0);
            SDL_RenderClear(m_renderer);
            continue;
        }
        if (layer && !depth) continue;
        SDL_Texture* from = depth ? m_layers[depth - 1] : m_target;
        if (layer) --depth;
        SDL_Texture* to = depth ? m_layers[depth - 1] : m_target;
        // What of it shows, and what around it takes part
        const float x0 = std::max({q.rect[0], q.clip[0], 0.0f}), y0 = std::max({q.rect[1], q.clip[1], 0.0f});
        const float x1 = std::min({q.rect[0] + q.rect[2], q.clip[2], static_cast<float>(m_targetW)}), y1 = std::min({q.rect[1] + q.rect[3], q.clip[3], static_cast<float>(m_targetH)});
        if (x1 > x0 && y1 > y0) {
            SDL_FRect area{x0, y0, x1 - x0, y1 - y0};
            if (SDL_Texture* picture = blurredPart(from, q.softness, area, blurred++)) {
                Quad shown = q;
                shown.flags = kQuadImage | (q.flags & ~(kQuadKinds | kQuadLayerEnd));
                shown.color0 = q.color1 | 0xFFFFFFu, shown.color1 = 0;
                shown.uv[0] = (q.rect[0] - area.x) / area.w, shown.uv[1] = (q.rect[1] - area.y) / area.h;
                shown.uv[2] = (q.rect[0] + q.rect[2] - area.x) / area.w, shown.uv[3] = (q.rect[1] + q.rect[3] - area.y) / area.h;
                SDL_SetRenderTarget(m_renderer, to);
                triangles(&shown, 1, picture);
            }
        }
        SDL_SetRenderClipRect(m_renderer, nullptr);
        SDL_SetRenderTarget(m_renderer, to);
    }
}

// The area of a texture of the preview's size, blurred; area grows to what the picture holds. Shrunk by halves first, so little is read back
SDL_Texture* App::blurredPart(SDL_Texture* from, float radius, SDL_FRect& area, size_t index) {
    size_t halves = 0;
    while (halves < 6 && radius / static_cast<float>(1u << halves) > 6.0f) ++halves;
    const float unit = static_cast<float>(1u << halves), reach = radius + unit;
    const float x0 = std::max(std::floor((area.x - reach) / unit) * unit, 0.0f), y0 = std::max(std::floor((area.y - reach) / unit) * unit, 0.0f);
    const float x1 = std::min(std::ceil((area.x + area.w + reach) / unit) * unit, static_cast<float>(m_targetW)), y1 = std::min(std::ceil((area.y + area.h + reach) / unit) * unit, static_cast<float>(m_targetH));
    area = {x0, y0, x1 - x0, y1 - y0};
    SDL_BlendMode was = SDL_BLENDMODE_BLEND;
    SDL_FRect part = area;
    for (size_t i = 0; i < halves; ++i) {
        if (m_shrunk.size() <= i) {
            m_shrunk.push_back(SDL_CreateTexture(m_renderer, SDL_PIXELFORMAT_RGBA32, SDL_TEXTUREACCESS_TARGET, std::max(1, (m_targetW + 1) >> (i + 1)) + 1, std::max(1, (m_targetH + 1) >> (i + 1)) + 1));
            SDL_SetTextureScaleMode(m_shrunk.back(), SDL_SCALEMODE_LINEAR);
        }
        const SDL_FRect half{0.0f, 0.0f, std::max(part.w * 0.5f, 1.0f), std::max(part.h * 0.5f, 1.0f)};
        SDL_GetTextureBlendMode(from, &was), SDL_SetTextureBlendMode(from, SDL_BLENDMODE_NONE);
        SDL_SetRenderTarget(m_renderer, m_shrunk[i]);
        SDL_RenderTexture(m_renderer, from, &part, &half);
        SDL_SetTextureBlendMode(from, was);
        from = m_shrunk[i], part = half;
    }
    SDL_SetRenderTarget(m_renderer, from);
    const SDL_Rect read{static_cast<int>(part.x), static_cast<int>(part.y), std::max(1, static_cast<int>(std::ceil(part.w))), std::max(1, static_cast<int>(std::ceil(part.h)))};
    SDL_Surface* raw = SDL_RenderReadPixels(m_renderer, &read);
    SDL_Surface* pixels = raw ? SDL_ConvertSurface(raw, SDL_PIXELFORMAT_RGBA32) : nullptr;
    SDL_DestroySurface(raw);
    if (!pixels) return nullptr;
    Canvas canvas;
    canvas.clear(static_cast<u32>(pixels->w), static_cast<u32>(pixels->h));
    for (int y = 0; y < pixels->h; ++y)
        std::memcpy(&canvas.pixels[static_cast<size_t>(y) * canvas.width * 4], static_cast<const u8*>(pixels->pixels) + static_cast<size_t>(y) * static_cast<size_t>(pixels->pitch), static_cast<size_t>(canvas.width) * 4);
    SDL_DestroySurface(pixels);
    blur(canvas, radius / unit);
    if (m_blurred.size() <= index) m_blurred.resize(index + 1);
    SDL_Texture*& out = m_blurred[index];
    const int w = static_cast<int>(canvas.width), h = static_cast<int>(canvas.height);
    if (out && (out->w != w || out->h != h)) SDL_DestroyTexture(out), out = nullptr;
    if (!out) {
        out = SDL_CreateTexture(m_renderer, SDL_PIXELFORMAT_RGBA32, SDL_TEXTUREACCESS_STATIC, w, h);
        SDL_SetTextureScaleMode(out, SDL_SCALEMODE_LINEAR);
    }
    SDL_UpdateTexture(out, nullptr, canvas.pixels.data(), w * 4);
    area.w = static_cast<float>(w) * unit, area.h = static_cast<float>(h) * unit;
    return out;
}

void App::drawMaskedRun(const std::vector<Quad>& quads, size_t first, size_t last, size_t index) {
    // The part of the screen the masks leave, or an unmasked quad's own box
    float x0 = static_cast<float>(m_targetW), y0 = static_cast<float>(m_targetH), x1 = 0.0f, y1 = 0.0f;
    u64 stamp = 14695981039346656037ull ^ m_atlasStamp;
    const auto mix = [&](const Quad& q) {
        const auto* bytes = reinterpret_cast<const unsigned char*>(&q);
        for (size_t i = 0; i < sizeof(Quad); ++i) stamp = (stamp ^ bytes[i]) * 1099511628211ull;
    };
    for (size_t i = first; i < last; ++i) {
        mix(quads[i]);
        const u32 mask = quadMask(quads[i].flags);
        const Quad& m = mask && mask <= quads.size() ? quads[mask - 1] : quads[i];
        const float across = m.rect[2] + std::fabs(quadShear(m.flags)) * m.rect[3];
        const float reach = m.rotation != 0.0f || across != m.rect[2] ? std::sqrt(across * across + m.rect[3] * m.rect[3]) * 0.5f : 0.0f;
        const float cx = m.rect[0] + m.rect[2] * 0.5f, cy = m.rect[1] + m.rect[3] * 0.5f;
        const float hx = std::max(reach, m.rect[2] * 0.5f) + 1.0f, hy = std::max(reach, m.rect[3] * 0.5f) + 1.0f;
        x0 = std::min(x0, cx - hx), y0 = std::min(y0, cy - hy), x1 = std::max(x1, cx + hx), y1 = std::max(y1, cy + hy);
    }
    x0 = std::floor(std::max(x0, 0.0f)), y0 = std::floor(std::max(y0, 0.0f));
    x1 = std::ceil(std::min(x1, static_cast<float>(m_targetW))), y1 = std::ceil(std::min(y1, static_cast<float>(m_targetH)));
    if (x1 <= x0 || y1 <= y0) return;
    for (const Quad& q : quads)
        if ((q.flags & kQuadKinds) == kQuadMask) mix(q);
    // "blend add" and the others need what is drawn so far: read back, drawn over and put in its place
    const bool blended = std::any_of(quads.begin() + static_cast<std::ptrdiff_t>(first), quads.begin() + static_cast<std::ptrdiff_t>(last), [](const Quad& q) { return quadBlend(q.flags) != BlendMode::Normal; });
    if (m_maskedRuns.size() <= index) m_maskedRuns.resize(index + 1);
    MaskedRun& r = m_maskedRuns[index];
    if (!r.texture || r.stamp != stamp || blended) {
        std::vector<Quad> part;
        for (size_t i = 0; i < last; ++i) {
            if (i < first && (quads[i].flags & kQuadKinds) != kQuadMask) continue;
            Quad q = quads[i];
            q.rect[0] -= x0, q.rect[1] -= y0, q.clip[0] -= x0, q.clip[1] -= y0, q.clip[2] -= x0, q.clip[3] -= y0;
            part.push_back(q);
        }
        Canvas canvas;
        canvas.clear(static_cast<u32>(x1 - x0), static_cast<u32>(y1 - y0));
        if (blended) {
            const SDL_Rect from{static_cast<int>(x0), static_cast<int>(y0), static_cast<int>(canvas.width), static_cast<int>(canvas.height)};
            SDL_Surface* read = SDL_RenderReadPixels(m_renderer, &from);
            SDL_Surface* behind = read ? SDL_ConvertSurface(read, SDL_PIXELFORMAT_RGBA32) : nullptr;
            if (behind && behind->w == from.w && behind->h == from.h)
                for (int y = 0; y < behind->h; ++y)
                    std::memcpy(&canvas.pixels[static_cast<size_t>(y) * canvas.width * 4], static_cast<const u8*>(behind->pixels) + static_cast<size_t>(y) * static_cast<size_t>(behind->pitch), static_cast<size_t>(canvas.width) * 4);
            SDL_DestroySurface(behind), SDL_DestroySurface(read);
        }
        drawQuads(part, m_host.atlas(), canvas);
        const int w = static_cast<int>(canvas.width), h = static_cast<int>(canvas.height);
        if (r.texture && (r.w != w || r.h != h)) SDL_DestroyTexture(r.texture), r.texture = nullptr;
        if (!r.texture) {
            r.texture = SDL_CreateTexture(m_renderer, SDL_PIXELFORMAT_RGBA32, SDL_TEXTUREACCESS_STATIC, w, h);
            SDL_SetTextureBlendMode(r.texture, SDL_BLENDMODE_BLEND_PREMULTIPLIED);
        }
        SDL_UpdateTexture(r.texture, nullptr, canvas.pixels.data(), w * 4);
        r.stamp = stamp, r.x = static_cast<int>(x0), r.y = static_cast<int>(y0), r.w = w, r.h = h;
    }
    const SDL_FRect to{static_cast<float>(r.x), static_cast<float>(r.y), static_cast<float>(r.w), static_cast<float>(r.h)};
    SDL_SetRenderClipRect(m_renderer, nullptr);
    SDL_RenderTexture(m_renderer, r.texture, nullptr, &to);
}

// picture: what the images are taken from instead of the atlas, its colors times its alpha
void App::drawList(SDL_Texture* picture) {
    static std::vector<SDL_Vertex> verts;
    verts.resize(m_list.vertices.size());
    for (size_t i = 0; i < verts.size(); ++i) {
        const DrawVertex& v = m_list.vertices[i];
        verts[i].position = SDL_FPoint{v.x, v.y};
        verts[i].tex_coord = SDL_FPoint{v.u, v.v};
        verts[i].color = SDL_FColor{(v.color & 0xFF) / 255.0f, ((v.color >> 8) & 0xFF) / 255.0f, ((v.color >> 16) & 0xFF) / 255.0f,
                                    (v.color >> 24) / 255.0f};
    }
    for (const DrawCommand& c : m_list.commands) {
        const float x0 = std::max(c.clip[0], 0.0f), y0 = std::max(c.clip[1], 0.0f);
        const float x1 = std::min(c.clip[2], static_cast<float>(m_targetW)), y1 = std::min(c.clip[3], static_cast<float>(m_targetH));
        if (x1 <= x0 || y1 <= y0) continue;
        const SDL_Rect clip{static_cast<int>(x0), static_cast<int>(y0), static_cast<int>(std::ceil(x1 - x0)), static_cast<int>(std::ceil(y1 - y0))};
        SDL_SetRenderClipRect(m_renderer, &clip);
        // SDL multiplies nothing by itself in a blend of its own, so the vertex colors come premultiplied. A picture's or a text's texels don't:
        // see-through parts of those come out a little off here
        const bool premultiplied = picture || c.blend == BlendMode::Invert || c.blend == BlendMode::Screen || c.blend == BlendMode::Multiply;
        if (premultiplied) {
            for (u32 i = c.firstIndex; i < c.firstIndex + c.indexCount; ++i) {
                const u32 color = m_list.vertices[m_list.indices[i]].color;
                const float alpha = (color >> 24) / 255.0f;
                verts[m_list.indices[i]].color = SDL_FColor{(color & 0xFF) / 255.0f * alpha, ((color >> 8) & 0xFF) / 255.0f * alpha, ((color >> 16) & 0xFF) / 255.0f * alpha, alpha};
            }
        }
        const auto factors = [](SDL_BlendFactor from, SDL_BlendFactor to) {
            return SDL_ComposeCustomBlendMode(from, to, SDL_BLENDOPERATION_ADD, SDL_BLENDFACTOR_ONE, SDL_BLENDFACTOR_ONE_MINUS_SRC_ALPHA, SDL_BLENDOPERATION_ADD);
        };
        const SDL_BlendMode mode = c.blend == BlendMode::Invert     ? factors(SDL_BLENDFACTOR_ONE_MINUS_DST_COLOR, SDL_BLENDFACTOR_ONE_MINUS_SRC_COLOR)
                                   : c.blend == BlendMode::Add      ? SDL_BLENDMODE_ADD
                                   : c.blend == BlendMode::Multiply ? factors(SDL_BLENDFACTOR_DST_COLOR, SDL_BLENDFACTOR_ONE_MINUS_SRC_ALPHA)
                                   : c.blend == BlendMode::Screen   ? factors(SDL_BLENDFACTOR_ONE_MINUS_DST_COLOR, SDL_BLENDFACTOR_ONE)
                                                                    : picture                          ? SDL_BLENDMODE_BLEND_PREMULTIPLIED
                                                                    : SDL_BLENDMODE_BLEND;
        SDL_Texture* tex = nullptr;
        if (picture && c.texture == DrawTexture::Images) tex = picture;
        else if (c.texture != DrawTexture::None) {
            const std::vector<SDL_Texture*>& pages = m_atlasTextures[c.texture == DrawTexture::Glyphs ? 0 : 1];
            if (c.page < pages.size()) tex = pages[c.page];
        }
        SDL_BlendMode was = SDL_BLENDMODE_BLEND;
        if (c.blend != BlendMode::Normal || picture) {
            if (tex) SDL_GetTextureBlendMode(tex, &was), SDL_SetTextureBlendMode(tex, mode);
            else SDL_SetRenderDrawBlendMode(m_renderer, mode);
        }
        SDL_RenderGeometry(m_renderer, tex, verts.data(), static_cast<int>(verts.size()), reinterpret_cast<const int*>(&m_list.indices[c.firstIndex]),
                           static_cast<int>(c.indexCount));
        if (c.blend != BlendMode::Normal || picture) {
            if (tex) SDL_SetTextureBlendMode(tex, was);
            else SDL_SetRenderDrawBlendMode(m_renderer, SDL_BLENDMODE_BLEND);
        }
    }
}

int App::pickNode(float x, float y) const {
    if (m_screen == kNoScreen) return -1;
    int best = -1;
    u32 bestDepth = 0;
    for (const NodeBox& b : m_ui->boxes(m_screen))
        if (b.visible && !untouchable(b.node) && x >= b.x && y >= b.y && x < b.x + b.w && y < b.y + b.h && (best < 0 || b.depth >= bestDepth))
            best = static_cast<int>(b.node), bestDepth = b.depth;
    return best;
}

bool App::isWholeWidget(const Path& path) const {
    const SourceNode* n = findNode(m_source, path);
    const int d = docNode(path);
    if (!n || path.empty() || d < 0) return false;
    if (n->kind == "use") return true;
    const Node& node = m_doc.nodes[static_cast<size_t>(d)];
    if (!node.dragGroup.empty() || !node.dropGroup.empty() || !node.opens.empty()) return true;
    if (node.widget != WidgetKind::None && node.widget != WidgetKind::List && node.widget != WidgetKind::Scroll) return true;
    if (n->children.size() != 1) return false; // a bar or a text box: the frame around its one working part
    Path inside = path;
    inside.push_back(0);
    const int c = docNode(inside);
    if (c < 0) return false;
    const Node& part = m_doc.nodes[static_cast<size_t>(c)];
    return part.widget == WidgetKind::TextInput || !part.widthRatioField.empty() || !part.sweepField.empty();
}

App::Path App::pickedPath(const Path& hit) const {
    const auto startsWith = [](const Path& p, const Path& start) { return p.size() >= start.size() && std::equal(start.begin(), start.end(), p.begin()); };
    size_t from = 1; // below a popup that shows, what opened it is not in the way
    for (size_t depth = 1; depth <= hit.size(); ++depth) {
        const SourceNode* n = findNode(m_source, Path(hit.begin(), hit.begin() + static_cast<std::ptrdiff_t>(depth)));
        if (n && !n->name.empty() && std::any_of(m_doc.nodes.begin(), m_doc.nodes.end(), [&](const Node& o) { return o.opens == n->name; })) from = depth;
    }
    Path outer = hit;
    for (size_t depth = from; depth < hit.size(); ++depth) {
        const Path p(hit.begin(), hit.begin() + static_cast<std::ptrdiff_t>(depth));
        if (isWholeWidget(p)) {
            outer = p;
            break;
        }
    }
    if (m_hasSelection && m_also.empty() && !m_selected.empty()) {
        if (m_selected.size() >= outer.size() && startsWith(hit, m_selected)) return m_selected; // on what is selected: it stays
        if (m_selected.size() > outer.size() && startsWith(m_selected, outer)) // inside the same widget: beside the selected one
            return Path(hit.begin(), hit.begin() + static_cast<std::ptrdiff_t>(std::min(m_selected.size(), hit.size())));
    }
    return outer;
}

void App::findDrop(float lx, float ly) {
    const float grab[2] = {m_reorder.grab[0], m_reorder.grab[1]};
    m_reorder = {};
    m_reorder.grab[0] = grab[0], m_reorder.grab[1] = grab[1];
    const std::vector<Path> moving = selectedNodes();
    const auto isMoving = [&](const Path& p) {
        return std::any_of(moving.begin(), moving.end(), [&](const Path& m) { return p.size() >= m.size() && std::equal(m.begin(), m.end(), p.begin()); });
    };
    const std::vector<NodeBox> boxes = m_ui->boxes(m_screen);
    const NodeBox* best = nullptr;
    for (const NodeBox& b : boxes) {
        if (!b.visible || b.node >= m_docPaths.size() || untouchable(b.node) || lx < b.x || ly < b.y || lx >= b.x + b.w || ly >= b.y + b.h) continue;
        const Path& p = m_docPaths[b.node];
        const SourceNode* n = findNode(m_source, p);
        if (!n || p.empty() || isMoving(p) || !isContainer(*n, m_doc, m_theme)) continue;
        if (!best || b.depth >= best->depth) best = &b;
    }
    const Path parent = best ? m_docPaths[best->node] : Path{};
    const SourceNode* into = findNode(m_source, parent);
    NodeBox area{};
    if (!into || !canMoveTo(parent) || !boxOf(parent, area)) return;
    m_reorder.valid = true, m_reorder.parent = parent, m_reorder.at = static_cast<u32>(into->children.size());
    std::string layout;
    if (!getStyledProperty(*into, "layout", m_doc, m_theme, layout)) {
        m_reorder.free = true;
        m_reorder.pos[0] = std::round(lx - m_reorder.grab[0] - area.x), m_reorder.pos[1] = std::round(ly - m_reorder.grab[1] - area.y);
        NodeBox own{};
        if (selectedBox(own)) {
            const float box[4] = {area.x + m_reorder.pos[0], area.y + m_reorder.pos[1], own.w, own.h};
            std::copy(box, box + 4, m_reorder.line);
        }
        return;
    }
    const std::vector<std::string> w = words(layout);
    const bool row = !w.empty() && (w[0] == "row" || w[0] == "grid");
    const bool wraps = !w.empty() && (w[0] == "grid" || std::find(w.begin(), w.end(), "wrap") != w.end());
    const bool reverse = std::find(w.begin(), w.end(), "reverse") != w.end();
    NodeBox last{};
    bool any = false;
    for (u32 c = 0; c < into->children.size(); ++c) {
        Path child = parent;
        child.push_back(c);
        NodeBox b{};
        if (isMoving(child) || !boxOf(child, b)) continue;
        bool before = row ? lx < b.x + b.w * 0.5f : ly < b.y + b.h * 0.5f;
        if (reverse) before = !before;
        if (wraps) before = ly < b.y || (ly < b.y + b.h && before);
        if (before) {
            m_reorder.at = c;
            const float edge[4] = {b.x, b.y, row ? b.x : b.x + b.w, row ? b.y + b.h : b.y};
            std::copy(edge, edge + 4, m_reorder.line);
            if (reverse) (row ? m_reorder.line[0] : m_reorder.line[1]) += row ? b.w : b.h, (row ? m_reorder.line[2] : m_reorder.line[3]) += row ? b.w : b.h;
            return;
        }
        last = b, any = true;
    }
    const NodeBox& b = any ? last : area;
    const bool end = any && !reverse;
    const float edge[4] = {row && end ? b.x + b.w : b.x, !row && end ? b.y + b.h : b.y, row ? (end ? b.x + b.w : b.x) : b.x + b.w, row ? b.y + b.h : (end ? b.y + b.h : b.y)};
    std::copy(edge, edge + 4, m_reorder.line);
}

void App::nudge(int dx, int dy, float step) {
    float at[2];
    if (movableCount() > 0) {
        const std::string before = m_text;
        for (const Path& path : selectedNodes())
            if (designPos(path, at))
                if (SourceNode* n = findNode(m_source, path)) setPlaced(*n, "pos", wholePair(at[0] + static_cast<float>(dx) * step, at[1] + static_cast<float>(dy) * step));
        sourceEdited();
        if (m_text != before) {
            if (m_time - m_nudgeAt > 0.8 || before != m_nudgeText) pushUndo(before);
            m_nudgeAt = m_time, m_nudgeText = m_text;
        }
        return;
    }
    const int d = docNode(m_selected);
    if (!m_also.empty() || d <= 0) return;
    const int around = m_doc.nodes[static_cast<size_t>(d)].parent;
    const Path parent(m_selected.begin(), m_selected.end() - 1);
    const SourceNode* p = findNode(m_source, parent);
    std::string layout;
    if (around < 0 || !p || !getStyledProperty(*p, "layout", m_doc, m_theme, layout)) return;
    const std::vector<std::string> w = words(layout);
    if (w.empty() || w[0] == "map" || (w[0] == "row" && !dx) || (w[0] == "column" && !dy)) return;
    int by = dx + dy;
    if (std::find(w.begin(), w.end(), "reverse") != w.end()) by = -by;
    const int from = static_cast<int>(m_selected.back()), to = from + by;
    if (to < 0 || to >= static_cast<int>(p->children.size())) return;
    moveSelection(parent, static_cast<u32>(by < 0 ? to : to + 1));
}

void App::dropReorder() {
    if (!m_reorder.valid) return;
    const std::vector<Path> moving = selectedNodes();
    if (moving.size() == 1 && !m_reorder.free && !moving[0].empty() && Path(moving[0].begin(), moving[0].end() - 1) == m_reorder.parent &&
        (m_reorder.at == moving[0].back() || m_reorder.at == moving[0].back() + 1))
        return; // where it is
    moveSelection(m_reorder.parent, m_reorder.at);
    if (m_reorder.free && m_also.empty() && m_hasSelection)
        if (SourceNode* n = findNode(m_source, m_selected)) {
            setPlaced(*n, "pos", wholePair(m_reorder.pos[0], m_reorder.pos[1]));
            sourceEdited();
        }
}

namespace {

std::string whole(float v) { return std::to_string(static_cast<int>(std::lround(v))); }

constexpr int kHandles[] = {1 | 4, 2 | 4, 1 | 8, 2 | 8, 1, 2, 4, 8}; // 1 left 2 right 4 top 8 bottom

ImVec2 handlePoint(int h, ImVec2 a, ImVec2 b) {
    return ImVec2((h & 1) ? a.x : (h & 2) ? b.x : (a.x + b.x) * 0.5f, (h & 4) ? a.y : (h & 8) ? b.y : (a.y + b.y) * 0.5f);
}

} // namespace

bool App::selectedBox(NodeBox& out) const { return m_hasSelection && boxOf(m_selected, out); }

// Move takes every selected node that has a place of its own (layout children and $tokens aren't dragged); resize changes only the
// dragged axes of one node
void App::startDrag(int kind, int handle, float mx, float my) {
    m_drag = kind, m_handle = handle;
    m_dragArmed = kind == 2 || kind == 3;
    m_dragStart[0] = mx, m_dragStart[1] = my;
    m_dragBefore = m_text;
    m_dragItems.clear(), m_dragOthers.clear();
    m_snap = {};
    if (kind >= 3) return;
    if (m_eyes.mirrored) { // the boxes aren't where the file puts them
        m_drag = 0;
        return;
    }
    const SourceNode* n = findNode(m_source, m_selected);
    NodeBox b{};
    if (!n || m_selected.empty() || m_source.exported || !m_sourceError.empty() || !selectedBox(b)) {
        m_drag = 0;
        return;
    }
    std::vector<Box> boxes;
    for (const Path& p : kind == 1 ? selectedNodes() : std::vector<Path>{m_selected}) {
        float at[2];
        NodeBox drawn{};
        if (!designPos(p, at) || !boxOf(p, drawn)) continue;
        m_dragItems.push_back({p, at[0], at[1]});
        boxes.push_back({drawn.x, drawn.y, drawn.w, drawn.h});
    }
    if (kind == 1 && m_dragItems.empty()) {
        const int d = docNode(m_selected);
        const int around = d < 0 ? -1 : m_doc.nodes[static_cast<size_t>(d)].parent;
        const LayoutKind layout = around < 0 ? LayoutKind::None : m_doc.nodes[static_cast<size_t>(around)].layout;
        m_drag = layout == LayoutKind::None || layout == LayoutKind::Map ? 0 : 5; // a layout places it: dragged to another place in one
        m_dragArmed = false;
        m_reorder = {};
        return;
    }
    if (kind == 2) {
        if (m_dragItems.empty()) m_handle &= ~(1 | 4); // the left/top edges need a pos
        if (m_handle == 0) {
            m_drag = 0;
            return;
        }
        boxes = {{b.x, b.y, b.w, b.h}};
        m_startPos[0] = m_dragItems.empty() ? 0.0f : m_dragItems[0].x;
        m_startPos[1] = m_dragItems.empty() ? 0.0f : m_dragItems[0].y;
        m_startSize[0] = b.w, m_startSize[1] = b.h; // hug/fill/$token start from the drawn size
        std::string value;
        if (atLine(*findNode(m_source, m_selected), "size", &value) || getStyledProperty(*n, "size", m_doc, m_theme, value)) {
            const std::vector<std::string> w = words(value);
            for (size_t i = 0; i < 2 && i < w.size(); ++i)
                if (float v; isNumber(w[i], v)) m_startSize[i] = v;
        }
    }
    // What the guides line up with: the parent and the nodes beside the dragged ones
    m_dragBox = boundsOf(boxes);
    const Path& first = m_dragItems.empty() ? m_selected : m_dragItems[0].path;
    const Path parent(first.begin(), first.end() - 1);
    NodeBox drawn{};
    m_dragParent = boxOf(parent, drawn) ? Box{drawn.x, drawn.y, drawn.w, drawn.h} : m_dragBox;
    if (const SourceNode* p = findNode(m_source, parent))
        for (u32 c = 0; c < p->children.size(); ++c) {
            Path beside = parent;
            beside.push_back(c);
            if (!isSelected(beside) && boxOf(beside, drawn)) m_dragOthers.push_back({drawn.x, drawn.y, drawn.w, drawn.h});
        }
}

void App::applyDrag(float dx, float dy, bool snap, float reach) {
    auto grid = [&](float v) { return snap ? std::round(v / 10.0f) * 10.0f : v; }; // Shift: 10-unit grid
    m_snap = {};
    if (!snap && reach > 0.0f) {
        Box b = m_dragBox;
        if (m_drag == 1) {
            b.x += dx, b.y += dy;
            m_snap = snapMove(b, m_dragOthers, m_dragParent, reach);
        } else {
            if (m_handle & 1) b.x += dx, b.w -= dx;
            if (m_handle & 2) b.w += dx;
            if (m_handle & 4) b.y += dy, b.h -= dy;
            if (m_handle & 8) b.h += dy;
            m_snap = snapResize(b, static_cast<u32>(m_handle), m_dragOthers, m_dragParent, reach);
        }
        snapToGuides(m_snap, b, m_drag == 1 ? 0u : static_cast<u32>(m_handle), ownGuides(true), ownGuides(false), reach);
        dx += m_snap.dx, dy += m_snap.dy;
    }
    if (m_drag == 1) {
        dx = grid(m_dragItems[0].x + dx) - m_dragItems[0].x, dy = grid(m_dragItems[0].y + dy) - m_dragItems[0].y;
        for (const DragItem& i : m_dragItems)
            if (SourceNode* n = findNode(m_source, i.path)) setPlaced(*n, "pos", wholePair(i.x + dx, i.y + dy));
    } else if (m_drag == 2) {
        SourceNode* n = findNode(m_source, m_selected);
        if (!n) return;
        float x = m_startPos[0], y = m_startPos[1], w = m_startSize[0], h = m_startSize[1];
        if (m_handle & 2) w = grid(x + w + dx) - x;
        if (m_handle & 8) h = grid(y + h + dy) - y;
        if (m_handle & 1) {
            const float right = x + w;
            x = grid(x + dx);
            w = right - x;
        }
        if (m_handle & 4) {
            const float bottom = y + h;
            y = grid(y + dy);
            h = bottom - y;
        }
        std::string value;
        std::vector<std::string> size = atLine(*n, "size", &value) || getStyledProperty(*n, "size", m_doc, m_theme, value) ? words(value) : std::vector<std::string>{};
        size.resize(2, "hug");
        if (m_handle & 3) size[0] = whole(std::max(w, 1.0f));
        if (m_handle & 12) size[1] = whole(std::max(h, 1.0f));
        setPlaced(*n, "size", size[0] + " " + size[1]);
        if (m_handle & 5) setPlaced(*n, "pos", whole(x) + " " + whole(y));
    }
    sourceEdited();
}

// The lines the dragged box is on, and the equal gaps with their size
void App::drawGuides(ImDrawList& draw, const std::function<ImVec2(float, float)>& toPanel) const {
    constexpr ImU32 kColor = IM_COL32(255, 80, 160, 255); // apart from the blue selection and the orange cut texts
    const float dpi = ImGui::GetStyle().FontScaleDpi;
    for (const SnapLine& l : m_snap.lines)
        draw.AddLine(l.vertical ? toPanel(l.at, l.from) : toPanel(l.from, l.at), l.vertical ? toPanel(l.at, l.to) : toPanel(l.to, l.at), kColor, dpi);
    for (const SnapGap& g : m_snap.gaps) {
        const ImVec2 a = g.vertical ? toPanel(g.at, g.from) : toPanel(g.from, g.at), b = g.vertical ? toPanel(g.at, g.to) : toPanel(g.to, g.at);
        const ImVec2 tick = g.vertical ? ImVec2(4.0f * dpi, 0.0f) : ImVec2(0.0f, 4.0f * dpi);
        draw.AddLine(a, b, kColor, dpi);
        for (const ImVec2& p : {a, b}) draw.AddLine(ImVec2(p.x - tick.x, p.y - tick.y), ImVec2(p.x + tick.x, p.y + tick.y), kColor, dpi);
        draw.AddText(ImVec2((a.x + b.x) * 0.5f + tick.x + 2.0f * dpi, (a.y + b.y) * 0.5f + tick.y), kColor, whole(g.to - g.from).c_str());
    }
}

// The node whose states the preview can show: the selected one, or the nearest one around it that has some (a click on a
// button often picks its label). -1: none
int App::stateNode() const {
    if (!m_hasSelection || m_docPaths.empty()) return -1;
    int best = -1;
    for (size_t i = 0; i < m_docPaths.size() && i < m_doc.nodes.size(); ++i) {
        const Node& d = m_doc.nodes[i];
        const auto& path = m_docPaths[i];
        const bool stateful = !d.states.empty() || !d.dragGroup.empty() || !d.dropGroup.empty() || (d.widget != WidgetKind::None && d.widget != WidgetKind::List && d.widget != WidgetKind::Scroll);
        if (!stateful || path.size() > m_selected.size() || !std::equal(path.begin(), path.end(), m_selected.begin())) continue;
        if (best < 0 || path.size() > m_docPaths[static_cast<size_t>(best)].size()) best = static_cast<int>(i);
    }
    return best;
}

// The row above the picture: the state the selected button, toggle or slider is shown in
// How the screen is shown: its size, the language, the values, and whether the mouse plays it or edits it
void App::drawPreviewBar() {
    const ImGuiStyle& style = ImGui::GetStyle();
    const float dpi = style.FontScaleDpi, pad = style.WindowPadding.x;
    ImGui::SetCursorPos(ImVec2(ImGui::GetCursorPosX() + pad, ImGui::GetCursorPosY() + pad * 0.5f));
    ImGui::BeginGroup(); // a second line starts where the first one does
    const float check = ImGui::GetFrameHeight();
    ImGui::SetNextItemWidth(150.0f * dpi);
    ImGui::Combo("##res", &m_resolution, [](void*, int i) { return kResolutions[i].name; }, nullptr, static_cast<int>(std::size(kResolutions)));
    if (!m_languages.empty()) {
        form::sameLineIfFits(70.0f * dpi);
        ImGui::SetNextItemWidth(70.0f * dpi);
        if (ImGui::BeginCombo("##lang", m_language == kPseudoLanguage ? tr("Stand-in texts") : m_language.c_str())) {
            for (const std::string& l : m_languages)
                if (ImGui::Selectable(l.c_str(), l == m_language)) setGameLanguage(l);
            if (ImGui::Selectable(tr("Stand-in texts"), m_language == kPseudoLanguage)) setGameLanguage(kPseudoLanguage);
            ImGui::SetItemTooltip("%s", tr("Every text a third longer and with accents, in brackets: shows what doesn't fit and what isn't translated"));
            ImGui::EndCombo();
        }
    }
    form::sameLineIfFits(150.0f * dpi);
    ImGui::SetNextItemWidth(150.0f * dpi);
    valueSetCombo("##previewset");
    form::sameLineIfFits(check + pad);
    if (iconButton(kIconEdit, tr("Pen"), false, tr("Draws a shape: click for a corner, drag for a curve, the first point or Enter ends it. On a selected shape it moves points and handles; a double click makes a point round or a corner"), m_pen.on)) m_shell.commands.run("Pen");
    form::sameLineIfFits(check + pad);
    if (iconButton(kIconCompare, tr("Before and after"), false, tr("The saved file on the left of a line you can drag, the screen as it is now on the right"), m_before.on)) {
        if (m_before.on) dropBefore();
        else m_shell.commands.run("Compare with the saved file");
    }
    form::sameLineIfFits(check + pad);
    if (iconButton(kIconInteract, tr("Interact"), false, tr("On: the preview gets the mouse, and the arrow keys, Enter or a gamepad move the focus. Off: clicks select nodes"), m_interact)) m_interact = !m_interact;
    ImGui::EndGroup();
}

const char* App::editedState() const {
    static constexpr const char* kWords[] = {nullptr, "hover", "pressed", "focus", "disabled", "checked", "show", "hide", "dragged", "drop"};
    if (m_interact || !m_also.empty() || m_state == State::Normal || stateNode() != m_stateNode) return nullptr;
    if (m_state == State::Invalid) return "invalid";
    return static_cast<size_t>(m_state) < std::size(kWords) ? kWords[static_cast<size_t>(m_state)] : nullptr;
}

const char* App::editedStateName() const {
    switch (m_state) {
    case State::Hover: return trn("Hover");
    case State::Pressed: return trn("Pressed");
    case State::Focus: return trn("Focus");
    case State::Disabled: return trn("Disabled");
    case State::Checked: return trn("On");
    case State::Dragged: return trn("Dragged");
    case State::Drop: return trn("Drop");
    case State::Invalid: return trn("Invalid");
    default: return trn("Normal");
    }
}

void App::drawStates() {
    struct Choice {
        State state;
        const char* name;
    };
    static constexpr Choice kChoices[] = {{State::Normal, trn("Normal")}, {State::Hover, trn("Hover")},       {State::Pressed, trn("Pressed")},
                                          {State::Focus, trn("Focus")},   {State::Disabled, trn("Disabled")}, {State::Checked, trn("On")},
                                          {State::Dragged, trn("Dragged")}, {State::Drop, trn("Drop")},
                                          {State::Invalid, trn("Invalid")}};
    const int node = stateNode();
    if (node != m_stateNode) m_state = State::Normal; // another node, or its place in the file changed
    m_stateNode = node;
    const float pad = ImGui::GetStyle().WindowPadding.x * 0.5f;
    ImGui::SetCursorPos(ImVec2(ImGui::GetCursorPosX() + pad * 2.0f, ImGui::GetCursorPosY() + pad));
    ImGui::BeginDisabled(node < 0);
    form::beginSegments();
    const Node* d = node >= 0 ? &m_doc.nodes[static_cast<size_t>(node)] : nullptr;
    for (const Choice& c : kChoices) {
        if (c.state == State::Checked && d && d->widget != WidgetKind::Toggle && d->widget != WidgetKind::Radio && d->opens.empty()) continue;
        if (c.state == State::Dragged && (!d || d->dragGroup.empty())) continue;
        if (c.state == State::Drop && (!d || d->dropGroup.empty())) continue;
        if (c.state == State::Invalid && (!d || d->widget != WidgetKind::TextInput)) continue;
        if (form::segment(tr(c.name), m_state == c.state)) m_state = c.state;
        const bool looks = c.state == State::Normal || !d || std::any_of(d->states.begin(), d->states.end(), [&](const StateOverride& o) { return o.state == c.state; });
        if (!looks) ImGui::SetItemTooltip("%s", tr("Nothing changes in this state: it has no \"on\" line"));
    }
    form::endSegments();
    ImGui::EndDisabled();
    ImGui::SameLine();
    ImGui::AlignTextToFramePadding();
    form::fitText(d ? d->name.c_str() : tr("Select a button, toggle or slider to see its states"), ImGui::GetContentRegionAvail().x - pad * 2.0f, ImGuiCol_TextDisabled);
    ImGui::SetCursorPosY(ImGui::GetCursorPosY() + pad - ImGui::GetStyle().ItemSpacing.y);
    m_ui->setPreviewState(m_screen, node, m_state);
    m_ui->setPreviewPopup(m_screen, node); // a popup can only be edited while it shows
}

// Where a gamepad's focus goes: an arrow for each move, from the side it leaves to the side it arrives at. Out of reach: red
void App::drawFocusMap(ImDrawList& draw, const std::function<ImVec2(float, float)>& toPanel) const {
    const float dpi = ImGui::GetStyle().FontScaleDpi;
    const ImU32 line = ImGui::GetColorU32(form::accent()), bad = ImGui::GetColorU32(mkkit::danger());
    const auto side = [&](const FocusStop& s, int dir, float shift) { // the middle of one side, moved along it
        const ImVec2 a = toPanel(s.x, s.y), b = toPanel(s.x + s.w, s.y + s.h);
        const ImVec2 mid((a.x + b.x) * 0.5f, (a.y + b.y) * 0.5f);
        return dir == 0 ? ImVec2(mid.x + shift, a.y) : dir == 1 ? ImVec2(mid.x + shift, b.y) : dir == 2 ? ImVec2(a.x, mid.y + shift) : ImVec2(b.x, mid.y + shift);
    };
    int only = -1; // under the mouse: its own moves alone, since a full menu is a web of arrows
    const ImVec2 mouse = ImGui::GetIO().MousePos;
    for (size_t i = 0; m_previewHovered && i < m_focusMap.stops.size(); ++i) {
        const FocusStop& s = m_focusMap.stops[i];
        const ImVec2 a = toPanel(s.x, s.y), b = toPanel(s.x + s.w, s.y + s.h);
        if (mouse.x >= a.x && mouse.y >= a.y && mouse.x < b.x && mouse.y < b.y) only = static_cast<int>(i);
    }
    for (size_t i = 0; i < m_focusMap.stops.size(); ++i) {
        const FocusStop& s = m_focusMap.stops[i];
        const bool first = static_cast<int>(i) == m_focusMap.first;
        const ImU32 color = s.reached && s.returns ? line : bad;
        draw.AddRect(toPanel(s.x, s.y), toPanel(s.x + s.w, s.y + s.h), color, 3.0f * dpi, 0, (first ? 3.0f : 1.5f) * dpi);
        for (int dir = 0; dir < 4; ++dir) {
            if (s.next[dir] < 0 || s.next[dir] == static_cast<int>(i) || (only >= 0 && only != static_cast<int>(i))) continue;
            const float shift = (dir == 0 || dir == 2 ? -5.0f : 5.0f) * dpi; // there and back side by side
            const ImVec2 from = side(s, dir, shift), to = side(m_focusMap.stops[static_cast<size_t>(s.next[dir])], dir ^ 1, shift);
            const ImVec2 d(to.x - from.x, to.y - from.y);
            const float length = std::sqrt(d.x * d.x + d.y * d.y);
            if (length < 1.0f) continue;
            const ImVec2 u(d.x / length, d.y / length);
            const float head = std::min(7.0f * dpi, length);
            draw.AddLine(from, ImVec2(to.x - u.x * head, to.y - u.y * head), color, 1.5f * dpi);
            draw.AddTriangleFilled(to, ImVec2(to.x - u.x * head - u.y * head * 0.5f, to.y - u.y * head + u.x * head * 0.5f),
                                   ImVec2(to.x - u.x * head + u.y * head * 0.5f, to.y - u.y * head - u.x * head * 0.5f), color);
        }
    }
    const ImVec2 at(toPanel(0, 0).x + 8.0f * dpi, toPanel(0, 0).y + 8.0f * dpi);
    if (!m_focusMap.stops.empty() && !m_focusMap.navigation)
        draw.AddText(at, ImGui::GetColorU32(mkkit::warning()), tr("Mouse only: the board has no navigation line, so a gamepad can't move here"));
    else if (m_focusMap.stops.empty()) draw.AddText(at, ImGui::GetColorU32(mkkit::gray(11)), tr("This screen has nothing to focus"));
}

void App::drawPreview(double dt) {
    m_previewHovered = false;
    bool* open = m_shell.dock.panel("Preview"); // nullptr: closed
    if (!open) return;
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
    ImGui::Begin(panelTitle(kIconPreview, "Preview").c_str(), open, m_interact || (m_hasSelection && !m_selected.empty()) ? ImGuiWindowFlags_NoNavInputs : 0); // the arrow keys are the screen's, or move the selection
    ImGui::PopStyleVar();
    drawTabs();
    drawPreviewBar();
    if (m_screen == kNoScreen) {
        if (m_files.empty() && m_moduleFiles.empty()) {
            mkkit::emptyState(tr("This project has no screens yet"));
            const char* label = tr("New screen");
            ImGui::SetCursorPosX((ImGui::GetWindowWidth() - ImGui::CalcTextSize(label).x - 60.0f * ImGui::GetStyle().FontScaleDpi) * 0.5f);
            ImGui::SetCursorPosY(ImGui::GetWindowHeight() * 0.5f + ImGui::GetFrameHeightWithSpacing() * 1.5f);
            if (mkkit::actionButton(kIconAdd, label, {.primary = true, .iconFont = iconFont})) m_nameDialog = 1;
        } else mkkit::emptyState(tr("Pick a .ui file on the left"));
        ImGui::End();
        return;
    }
    if (!m_interact) drawStates();
    else {
        m_ui->setPreviewState(m_screen, -1, State::Normal); // the mouse makes the states itself
        m_ui->setPreviewPopup(m_screen, -1);
    }
    const Resolution& res = kResolutions[m_resolution];
    const ImVec2 cursor = ImGui::GetCursorScreenPos();
    const ImVec2 avail = ImGui::GetContentRegionAvail();
    const float ruler = rulersShown() ? kRuler * ImGui::GetStyle().FontScaleDpi : 0.0f; // the picture keeps clear of them
    const float fit = std::max(0.05f, std::min((avail.x - ruler) / res.w, (avail.y - ruler) / res.h)) * m_zoom;
    const ImVec2 size(res.w * fit, res.h * fit);
    const ImVec2 pos(std::floor(cursor.x + (avail.x + ruler - size.x) * 0.5f + m_panX), std::floor(cursor.y + (avail.y + ruler - size.y) * 0.5f + m_panY));

    // The whole panel takes the mouse (zoom and pan work outside the picture too)
    ImGui::SetCursorScreenPos(cursor);
    ImGui::SetNextItemAllowOverlap(); // a button over the picture
    ImGui::InvisibleButton("##preview", ImVec2(std::max(avail.x, 1.0f), std::max(avail.y, 1.0f)),
                           ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonMiddle);
    const bool hovered = ImGui::IsItemHovered();
    m_previewHovered = hovered;
    SourceNode dropped; // a library item let go over the preview
    if (ImGui::BeginDragDropTarget()) {
        if (const ImGuiPayload* p = ImGui::AcceptDragDropPayload("MKUI_WIDGET")) {
            const int index = *static_cast<const int*>(p->Data);
            if (index >= 0 && index < static_cast<int>(std::size(kWidgets))) parseNodeText(kWidgets[index].text, dropped);
        } else if (const ImGuiPayload* c = ImGui::AcceptDragDropPayload("MKUI_COMPONENT")) {
            dropped.kind = "use";
            dropped.args.assign(static_cast<const char*>(c->Data), static_cast<size_t>(c->DataSize));
            dropped.name = utf8Of(pathOf(dropped.args).stem());
        }
        ImGui::EndDragDropTarget();
    }
    if (std::string asset; mkkit::acceptAsset(asset, {".ui", ".png", ".jpg", ".jpeg", ".tga", ".bmp"})) { // out of Assets or another tool
        const std::string stem = utf8Of(pathOf(asset).stem());
        if (!mkkit::hasExtension(asset, {".ui"})) {
            parseNodeText("image " + stem + "\n  size 96 96\n  src " + asset + "\nend\n", dropped);
        } else if (asset.rfind("ui/components/", 0) == 0) {
            dropped.kind = "use", dropped.args = asset, dropped.name = stem;
        } else openAsset(asset);
    }
    ImGuiIO& io = ImGui::GetIO();
    const ImVec2 mouse = io.MousePos;
    const float mx = (mouse.x - pos.x) / fit, my = (mouse.y - pos.y) / fit; // preview pixels
    const bool overPicture = hovered && mx >= 0 && my >= 0 && mx < res.w && my < res.h;

    FrameInput input;
    static float lastX = 0, lastY = 0;
    if (m_interact && overPicture) {
        input.mouse = true;
        input.mouseX = mx, input.mouseY = my;
        input.mouseDown = ImGui::IsMouseDown(ImGuiMouseButton_Left);
        input.mousePressed = ImGui::IsMouseClicked(ImGuiMouseButton_Left);
        input.mouseMoved = mx != lastX || my != lastY;
        input.wheel = io.MouseWheel;
        input.altPressed = ImGui::IsMouseClicked(ImGuiMouseButton_Right);
        input.shift = io.KeyShift;
    }
    lastX = mx, lastY = my;
    std::string typed;
    std::vector<TextKey> keys;
    const bool typing = m_interact && (hovered || ImGui::IsWindowFocused()) && !io.WantTextInput && m_ui->editingText();
    if (void* sdl = window; sdl && typing != m_typing) { // ImGui only turns text input on for its own fields
        if (typing) SDL_StartTextInput(static_cast<SDL_Window*>(sdl));
        else SDL_StopTextInput(static_cast<SDL_Window*>(sdl));
        m_typing = typing;
    }
    if (typing) {
        input.typing = true;
        for (const ImWchar c : io.InputQueueCharacters) {
            char utf8[5] = {};
            ImTextCharToUtf8(utf8, static_cast<unsigned int>(c));
            typed += utf8;
        }
        const auto key = [&](ImGuiKey k, TextKey::Kind kind) {
            if (ImGui::IsKeyPressed(k, true)) keys.push_back({kind, io.KeyShift, io.KeyCtrl});
        };
        key(ImGuiKey_LeftArrow, TextKey::Kind::Left);
        key(ImGuiKey_RightArrow, TextKey::Kind::Right);
        key(ImGuiKey_UpArrow, TextKey::Kind::Up);
        key(ImGuiKey_DownArrow, TextKey::Kind::Down);
        key(ImGuiKey_Home, TextKey::Kind::Home);
        key(ImGuiKey_End, TextKey::Kind::End);
        key(ImGuiKey_Backspace, TextKey::Kind::Backspace);
        key(ImGuiKey_Delete, TextKey::Kind::Delete);
        if (io.KeyCtrl) {
            key(ImGuiKey_A, TextKey::Kind::SelectAll);
            key(ImGuiKey_C, TextKey::Kind::Copy);
            key(ImGuiKey_X, TextKey::Kind::Cut);
            key(ImGuiKey_V, TextKey::Kind::Paste);
            key(ImGuiKey_Z, io.KeyShift ? TextKey::Kind::Redo : TextKey::Kind::Undo);
            key(ImGuiKey_Y, TextKey::Kind::Redo);
        }
        input.text = &typed;
        input.textKeys = keys.data(), input.textKeyCount = static_cast<u32>(keys.size());
        input.enter = ImGui::IsKeyPressed(ImGuiKey_Enter, false);
        input.escape = ImGui::IsKeyPressed(ImGuiKey_Escape, false);
        input.shift = io.KeyShift;
        input.tab = ImGui::IsKeyPressed(ImGuiKey_Tab, true) ? (io.KeyShift ? -1 : 1) : 0;
    }
    if (m_interact && (hovered || ImGui::IsWindowFocused()) && !io.WantTextInput) {
        const auto pressed = [](ImGuiKey key, ImGuiKey pad, bool repeat) { return ImGui::IsKeyPressed(key, repeat) || ImGui::IsKeyPressed(pad, repeat); };
        input.navigation = true;
        input.up = pressed(ImGuiKey_UpArrow, ImGuiKey_GamepadDpadUp, true) || ImGui::IsKeyPressed(ImGuiKey_GamepadLStickUp);
        input.down = pressed(ImGuiKey_DownArrow, ImGuiKey_GamepadDpadDown, true) || ImGui::IsKeyPressed(ImGuiKey_GamepadLStickDown);
        input.left = pressed(ImGuiKey_LeftArrow, ImGuiKey_GamepadDpadLeft, true) || ImGui::IsKeyPressed(ImGuiKey_GamepadLStickLeft);
        input.right = pressed(ImGuiKey_RightArrow, ImGuiKey_GamepadDpadRight, true) || ImGui::IsKeyPressed(ImGuiKey_GamepadLStickRight);
        input.confirm = pressed(ImGuiKey_Enter, ImGuiKey_GamepadFaceDown, false);
        input.back = pressed(ImGuiKey_Escape, ImGuiKey_GamepadFaceRight, false);
    }
    const Uint64 begin = SDL_GetTicksNS();
    const Viewport viewport = viewportOf(res);
    m_ui->update(input, viewport, dt);
    recordFrame(input, dt);
    if (m_space.on) placeInSpace(res.w, res.h);
    for (const SoundCue& s : m_ui->sounds()) {
        m_actions.push_back(trf("sound %s", s.event.c_str()) + (s.node.empty() ? "" : "  (" + s.node + ")"));
        if (m_actions.size() > 50) m_actions.erase(m_actions.begin());
    }
    for (const Action& a : m_ui->actions()) {
        m_actions.push_back(a.name + (a.node.empty() ? "" : "  (" + a.node + ")") +
                            (a.dragNode.empty() ? "" : "  <- " + a.dragNode + (a.dragIndex < 0 ? "" : " " + std::to_string(a.dragIndex))));
        if (m_actions.size() > 50) m_actions.erase(m_actions.begin());
        followFlow(a.name);
    }
    m_ui->render(); // timed here; renderPreview takes the same quads again
    noteFrame();
    m_uiMs += (static_cast<float>(SDL_GetTicksNS() - begin) * 1e-6f - m_uiMs) * (m_uiMs == 0.0f ? 1.0f : 0.05f);
    renderPreview(res.w, res.h);
    m_focusMap = m_ui->focusMap(m_screen);
    ImDrawList* draw = ImGui::GetWindowDrawList();
    // In 16 pieces: SDL's software renderer (no GPU: virtual machines, remote desktops) leaves out half of one large textured quad
    constexpr int kPieces = 4;
    for (int gy = 0; gy < kPieces; ++gy)
        for (int gx = 0; gx < kPieces; ++gx) {
            const ImVec2 a(gx / float(kPieces), gy / float(kPieces)), b((gx + 1) / float(kPieces), (gy + 1) / float(kPieces));
            draw->AddImage(static_cast<ImTextureID>(reinterpret_cast<intptr_t>(m_target)), ImVec2(pos.x + size.x * a.x, pos.y + size.y * a.y),
                           ImVec2(pos.x + size.x * b.x, pos.y + size.y * b.y), a, b);
        }
    if (m_space.on) { // no nodes are picked or moved there: a drag turns the panel
        if (!m_interact && ImGui::IsItemActive()) {
            m_space.yaw = std::clamp(m_space.yaw + io.MouseDelta.x * 0.4f, -80.0f, 80.0f);
            m_space.pitch = std::clamp(m_space.pitch + io.MouseDelta.y * 0.4f, -80.0f, 80.0f);
        }
        m_drag = 0;
        ImGui::End();
        return;
    }

    const bool onSplit = drawBefore(*draw, pos, size, hovered && !m_interact && m_drag == 0);
    if (m_showSafe) { // what the device covers
        const ImU32 covered = IM_COL32(255, 80, 80, 45);
        const float w = static_cast<float>(res.w), h = static_cast<float>(res.h);
        const float edges[4][4] = {{0, 0, w, res.safe[0]}, {w - res.safe[1], 0, w, h}, {0, h - res.safe[2], w, h}, {0, 0, res.safe[3], h}};
        for (const auto& e : edges)
            if (e[2] > e[0] && e[3] > e[1]) draw->AddRectFilled(ImVec2(pos.x + e[0] * fit, pos.y + e[1] * fit), ImVec2(pos.x + e[2] * fit, pos.y + e[3] * fit), covered);
    }

    // Logical (board) units ↔ panel: screen pixel = origin + logical × scale
    const ScreenInfo info = m_ui->info(m_screen);
    const float unit = std::max(info.scale, 1e-4f);
    auto toPanel = [&](float x, float y) { return ImVec2(pos.x + (info.originX + x * unit) * fit, pos.y + (info.originY + y * unit) * fit); };
    m_onPanel[0] = toPanel(0, 0).x, m_onPanel[1] = toPanel(0, 0).y, m_onPanel[2] = unit * fit;
    m_panelAt[0] = cursor.x, m_panelAt[1] = cursor.y;
    const float lx = (mx - info.originX) / unit, ly = (my - info.originY) / unit;
    if (!dropped.kind.empty() && !m_source.exported && m_sourceError.empty()) dropNode(std::move(dropped), lx, ly);

    // Zoom at the mouse (wheel), pan with the middle button or Space + left, F fits again
    if (hovered && !m_interact && io.MouseWheel != 0.0f) {
        const float old = m_zoom;
        m_zoom = std::clamp(m_zoom * std::pow(1.15f, io.MouseWheel), 0.1f, 16.0f);
        const float k = m_zoom / old;
        const ImVec2 c(cursor.x + (avail.x + ruler) * 0.5f + m_panX, cursor.y + (avail.y + ruler) * 0.5f + m_panY); // picture center
        m_panX += (mouse.x - c.x) * (1.0f - k);
        m_panY += (mouse.y - c.y) * (1.0f - k);
    }
    if (hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Middle)) startDrag(3, 0, mouse.x, mouse.y);

    // Selected box and its handles
    NodeBox sel{};
    const bool hasBox = selectedBox(sel);
    const bool pen = m_pen.on && !m_interact && !m_eyes.mirrored && !m_source.exported && m_sourceError.empty();
    const bool handles = hasBox && !pen && !m_interact && m_also.empty() && !m_selected.empty() && !m_source.exported;
    ImVec2 a, b;
    int hoverHandle = 0;
    if (hasBox) {
        a = toPanel(sel.x, sel.y), b = toPanel(sel.x + sel.w, sel.y + sel.h);
        if (handles && hovered)
            for (int h : kHandles) {
                const ImVec2 p = handlePoint(h, a, b);
                if (std::fabs(mouse.x - p.x) <= 6 && std::fabs(mouse.y - p.y) <= 6) {
                    hoverHandle = h;
                    break;
                }
            }
    }
    const bool onRulers = drawRulers(*draw, cursor, ImVec2(cursor.x + avail.x, cursor.y + avail.y), toPanel, lx, ly, unit * fit, hovered && !pen && !hoverHandle);
    const int hoverNode = !onRulers && !m_interact && !pen && !onSplit && overPicture && !hoverHandle && m_drag == 0 ? pickNode(lx, ly) : -1;
    const bool mapped = !m_docPaths.empty();

    if (!m_interact && hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
        if (ImGui::IsKeyDown(ImGuiKey_Space)) startDrag(3, 0, mouse.x, mouse.y);
        else if (pen || onSplit || onRulers || m_timeline.pathHot >= 0) {} // drawPen, the before/after line or the animation's path takes it
        else if (hoverHandle) startDrag(2, hoverHandle, mouse.x, mouse.y);
        else {
            const bool hit = hoverNode >= 0 && mapped && static_cast<size_t>(hoverNode) < m_docPaths.size();
            const Path under = hit ? m_docPaths[static_cast<size_t>(hoverNode)] : Path{};
            const bool toggle = io.KeyShift || io.KeyCtrl;
            if (under.empty()) { // the board or outside it: a rectangle around nodes, or a plain click
                if (!toggle && hit) select(under);
                else if (!toggle) clearSelection();
                startDrag(4, toggle ? 1 : 0, mouse.x, mouse.y);
            } else if (io.KeyShift) toggleSelect(pickedPath(under));
            else {
                Path path = io.KeyCtrl ? under : pickedPath(under); // Ctrl: the innermost one
                bool typed = false;
                if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left) && !io.KeyCtrl) { // one level further in
                    const bool deeper = under.size() > path.size();
                    if (deeper) path = Path(under.begin(), under.begin() + static_cast<std::ptrdiff_t>(path.size() + 1));
                    if (path == under && startTyping(path)) select(path), typed = true;
                    else if (deeper) select(path), typed = true; // picked, not dragged
                }
                if (!typed) {
                    m_hasPressed = !m_also.empty() && isSelected(path); // a drag moves them all, a click selects this one
                    m_pressed = path;
                    if (!m_hasPressed) select(path);
                    startDrag(1, 0, mouse.x, mouse.y);
                    if (m_drag == 5) {
                        NodeBox own{};
                        if (selectedBox(own)) m_reorder.grab[0] = lx - own.x, m_reorder.grab[1] = ly - own.y;
                    }
                    if (m_drag == 0 && std::exchange(m_hasPressed, false)) select(path);
                }
            }
        }
    }
    // Arrows move the selection by 1 (Shift: by 10), in a layout they change its place
    if (!m_interact && !m_typing && !m_type.on && !m_pen.on && m_drag == 0 && !m_eyes.mirrored && ImGui::IsWindowFocused() && !io.WantTextInput && !io.KeyCtrl && !io.KeyAlt && canEditNode()) {
        const int dx = (ImGui::IsKeyPressed(ImGuiKey_RightArrow) ? 1 : 0) - (ImGui::IsKeyPressed(ImGuiKey_LeftArrow) ? 1 : 0);
        const int dy = (ImGui::IsKeyPressed(ImGuiKey_DownArrow) ? 1 : 0) - (ImGui::IsKeyPressed(ImGuiKey_UpArrow) ? 1 : 0);
        if (dx || dy) nudge(dx, dy, io.KeyShift ? 10.0f : 1.0f);
    }
    if (m_drag) {
        const bool down = ImGui::IsMouseDown(ImGuiMouseButton_Left) || ImGui::IsMouseDown(ImGuiMouseButton_Middle);
        const float dx = mouse.x - m_dragStart[0], dy = mouse.y - m_dragStart[1];
        if (m_drag == 3) m_panX += io.MouseDelta.x, m_panY += io.MouseDelta.y;
        else {
            if (!m_dragArmed && (std::fabs(dx) > 3 || std::fabs(dy) > 3)) m_dragArmed = true;
            if (m_drag == 5 && m_dragArmed && down) findDrop(lx, ly);
            else if (m_drag != 4 && m_drag != 5 && m_dragArmed && down) applyDrag(dx / (fit * unit), dy / (fit * unit), io.KeyShift, m_guides && !io.KeyCtrl ? 6.0f * ImGui::GetStyle().FontScaleDpi / (fit * unit) : 0.0f);
        }
        if (!down) {
            if (m_drag == 4 && m_dragArmed) { // every node that is wholly inside
                const ImVec2 lo(std::min(m_dragStart[0], mouse.x), std::min(m_dragStart[1], mouse.y)), hi(std::max(m_dragStart[0], mouse.x), std::max(m_dragStart[1], mouse.y));
                std::vector<Path> inside;
                if (m_handle && m_hasSelection) inside = selectedNodes(); // Shift, Ctrl: added to what is selected
                for (const NodeBox& nb : m_ui->boxes(m_screen)) {
                    const ImVec2 p = toPanel(nb.x, nb.y), q = toPanel(nb.x + nb.w, nb.y + nb.h);
                    if (nb.visible && nb.node < m_docPaths.size() && !untouchable(nb.node) && p.x >= lo.x && p.y >= lo.y && q.x <= hi.x && q.y <= hi.y) inside.push_back(m_docPaths[nb.node]);
                }
                if (inside = topPaths(std::move(inside)); !inside.empty()) selectAll(std::move(inside));
            }
            if ((m_drag == 1 || m_drag == 5) && !m_dragArmed && m_hasPressed) select(m_pressed);
            if (m_drag == 5 && m_dragArmed) dropReorder(), m_dragBefore = m_text; // moveSelection keeps its own undo step
            if (m_drag != 3 && m_dragBefore != m_text) pushUndo(m_dragBefore); // the whole drag is one undo step
            m_drag = 0;
            m_hasPressed = false;
            m_snap = {};
        }
    }

    if (hoverNode >= 0 && mapped && static_cast<size_t>(hoverNode) < m_docPaths.size()) { // what a click would take
        const Path& under = m_docPaths[static_cast<size_t>(hoverNode)];
        if (NodeBox nb{}; !under.empty() && boxOf(io.KeyCtrl ? under : pickedPath(under), nb) && !(hasBox && nb.node == sel.node))
            draw->AddRect(toPanel(nb.x, nb.y), toPanel(nb.x + nb.w, nb.y + nb.h), IM_COL32(255, 255, 255, 110));
    }
    if (m_drag == 5 && m_dragArmed && m_reorder.valid) { // where it would go
        constexpr ImU32 kColor = IM_COL32(255, 80, 160, 255);
        const float* l = m_reorder.line;
        if (m_reorder.free) draw->AddRect(toPanel(l[0], l[1]), toPanel(l[0] + l[2], l[1] + l[3]), kColor, 0, 0, 2.0f);
        else draw->AddLine(toPanel(l[0], l[1]), toPanel(l[2], l[3]), kColor, 3.0f * ImGui::GetStyle().FontScaleDpi);
    }
    for (const NodeBox& nb : m_ui->boxes(m_screen)) {
        if (!nb.visible) continue;
        if (nb.overflow) draw->AddRect(toPanel(nb.x, nb.y), toPanel(nb.x + nb.w, nb.y + nb.h), IM_COL32(255, 120, 60, 200));
    }
    if (hasBox) {
        draw->AddRect(a, b, IM_COL32(80, 170, 255, 255), 0, 0, 2.0f);
        if (handles)
            for (int h : kHandles) {
                const ImVec2 p = handlePoint(h, a, b);
                const bool hot = h == hoverHandle || (m_drag == 2 && h == m_handle);
                draw->AddRectFilled(ImVec2(p.x - 4, p.y - 4), ImVec2(p.x + 4, p.y + 4), hot ? IM_COL32(80, 170, 255, 255) : IM_COL32(255, 255, 255, 255));
                draw->AddRect(ImVec2(p.x - 4, p.y - 4), ImVec2(p.x + 4, p.y + 4), IM_COL32(30, 90, 170, 255));
            }
        if (const SourceNode* n = findNode(m_source, m_selected)) {
            const std::string label = n->name + "  " + whole(sel.w) + " x " + whole(sel.h);
            draw->AddText(ImVec2(a.x, b.y + 4), IM_COL32(80, 170, 255, 255), label.c_str());
        }
    }
    for (const Path& p : m_also)
        if (NodeBox nb{}; boxOf(p, nb)) draw->AddRect(toPanel(nb.x, nb.y), toPanel(nb.x + nb.w, nb.y + nb.h), IM_COL32(80, 170, 255, 255), 0, 0, 1.5f);
    if (m_drag == 4 && m_dragArmed) {
        const ImVec2 from(m_dragStart[0], m_dragStart[1]);
        draw->AddRectFilled(from, mouse, IM_COL32(80, 170, 255, 40));
        draw->AddRect(from, mouse, IM_COL32(80, 170, 255, 200));
    }
    drawGuides(*draw, toPanel);
    if (NodeBox typed{}; m_type.on && boxOf(m_type.path, typed)) {
        const ImVec2 p = toPanel(typed.x, typed.y), q = toPanel(typed.x + typed.w, typed.y + typed.h);
        drawTyping(p, q.x - p.x);
    } else if (m_type.on) endTyping(false);
    if (pen) drawPen(*draw, toPanel, lx, ly, 8.0f * ImGui::GetStyle().FontScaleDpi / (fit * unit), hovered && m_drag == 0 && !onSplit);
    if (!pen && !m_interact && !m_eyes.mirrored) drawAnimationPath(*draw, toPanel, lx, ly, 8.0f * ImGui::GetStyle().FontScaleDpi / (fit * unit), hovered && m_drag == 0 && !onSplit);
    else m_timeline.pathHot = -1;
    if (m_showFocus) drawFocusMap(*draw, toPanel);
    if (m_showFocus && !m_focusMap.stops.empty() && !m_focusMap.navigation && !m_source.exported && m_sourceError.empty()) { // one click under the warning
        const ImVec2 at = toPanel(0, 0);
        ImGui::SetCursorScreenPos(ImVec2(at.x + 8.0f * ImGui::GetStyle().FontScaleDpi, at.y + 8.0f * ImGui::GetStyle().FontScaleDpi + ImGui::GetTextLineHeightWithSpacing()));
        ImGui::SetNextItemAllowOverlap();
        if (ImGui::Button(tr("Turn on gamepad navigation")) && !m_source.root.children.empty()) {
            snapshot();
            setProperty(m_source.root.children[0], "navigation", "");
            sourceEdited();
        }
    }
    if (hoverHandle)
        ImGui::SetMouseCursor(hoverHandle == 1 || hoverHandle == 2   ? ImGuiMouseCursor_ResizeEW
                              : hoverHandle == 4 || hoverHandle == 8 ? ImGuiMouseCursor_ResizeNS
                              : hoverHandle == (1 | 4) || hoverHandle == (2 | 8) ? ImGuiMouseCursor_ResizeNWSE
                                                                                 : ImGuiMouseCursor_ResizeNESW);
    const std::string zoom = mkkit::format("%d%%", static_cast<int>(std::lround(fit * 100.0f))); // the mouse and keys are in the shortcuts list (F1)
    draw->AddText(ImVec2(cursor.x + 8, cursor.y + avail.y - ImGui::GetTextLineHeight() - 6), ImGui::GetColorU32(mkkit::gray(11)), zoom.c_str());
    ImGui::End();
}

} // namespace mkui::tool
