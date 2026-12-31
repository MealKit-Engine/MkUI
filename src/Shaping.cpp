#include "Shaping.h"

#ifdef MKUI_SHAPING
#include <hb.h>
#endif

namespace mkui {

#ifdef MKUI_SHAPING

bool shapingBuilt() { return true; }

std::shared_ptr<void> openShaper(const u8* data, size_t size, int) {
    hb_blob_t* blob = hb_blob_create(reinterpret_cast<const char*>(data), static_cast<unsigned>(size), HB_MEMORY_MODE_READONLY, nullptr, nullptr);
    hb_face_t* face = hb_face_create(blob, 0); // the first face, as stb_truetype is given
    hb_blob_destroy(blob);
    hb_font_t* font = hb_font_create(face); // in font units
    hb_face_destroy(face);
    return std::shared_ptr<void>(font, [](void* f) { hb_font_destroy(static_cast<hb_font_t*>(f)); });
}

void shapeWith(void* shaper, const u32* codepoints, size_t count, std::vector<ShapedPiece>& out) {
    hb_font_t* font = static_cast<hb_font_t*>(shaper);
    const float em = static_cast<float>(hb_face_get_upem(hb_font_get_face(font)));
    hb_buffer_t* buffer = hb_buffer_create();
    hb_buffer_add_codepoints(buffer, codepoints, static_cast<int>(count), 0, static_cast<int>(count));
    hb_buffer_guess_segment_properties(buffer);
    hb_shape(font, buffer, nullptr, 0);
    unsigned n = 0;
    const hb_glyph_info_t* info = hb_buffer_get_glyph_infos(buffer, &n);
    const hb_glyph_position_t* at = hb_buffer_get_glyph_positions(buffer, &n);
    out.reserve(n);
    for (unsigned i = 0; i < n; ++i)
        out.push_back({info[i].codepoint, info[i].cluster, static_cast<f32>(at[i].x_advance) / em, static_cast<f32>(at[i].x_offset) / em,
                       static_cast<f32>(at[i].y_offset) / em});
    hb_buffer_destroy(buffer);
}

#else

bool shapingBuilt() { return false; }
std::shared_ptr<void> openShaper(const u8*, size_t, int) { return {}; }
void shapeWith(void*, const u32*, size_t, std::vector<ShapedPiece>&) {}

#endif

} // namespace mkui
