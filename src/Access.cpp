#include "mkui/Access.h"

#include <algorithm>
#include <cmath>

namespace mkui {
namespace {

f32 toLinear(u32 c, int channel) {
    const f32 v = static_cast<f32>((c >> (channel * 8)) & 0xFF) / 255.0f;
    return v <= 0.04045f ? v / 12.92f : std::pow((v + 0.055f) / 1.055f, 2.4f);
}
u32 fromLinear(const f32 rgb[3], u32 alphaOf) {
    u32 out = alphaOf & 0xFF000000u;
    for (int i = 0; i < 3; ++i) {
        const f32 v = std::clamp(rgb[i], 0.0f, 1.0f), s = v <= 0.0031308f ? v * 12.92f : 1.055f * std::pow(v, 1.0f / 2.4f) - 0.055f;
        out |= static_cast<u32>(std::lround(s * 255.0f)) << (i * 8);
    }
    return out;
}
void seen(const f32 in[3], ColorVision vision, f32 out[3]) {
    static constexpr f32 kSight[4][9] = {
        {0.152286f, 1.052583f, -0.204868f, 0.114503f, 0.786281f, 0.099216f, -0.003882f, -0.048116f, 1.051998f},
        {0.367322f, 0.860646f, -0.227968f, 0.280085f, 0.672501f, 0.047413f, -0.011820f, 0.042940f, 0.968881f},
        {1.255528f, -0.076749f, -0.178779f, -0.078411f, 0.930809f, 0.147602f, 0.004733f, 0.691367f, 0.303900f},
        {0.2126f, 0.7152f, 0.0722f, 0.2126f, 0.7152f, 0.0722f, 0.2126f, 0.7152f, 0.0722f},
    };
    const f32* m = kSight[static_cast<size_t>(vision) - 1];
    for (int i = 0; i < 3; ++i) out[i] = m[i * 3] * in[0] + m[i * 3 + 1] * in[1] + m[i * 3 + 2] * in[2];
}

} // namespace

u32 simulateColorVision(u32 color, ColorVision vision) {
    if (vision == ColorVision::Normal) return color;
    const f32 in[3] = {toLinear(color, 0), toLinear(color, 1), toLinear(color, 2)};
    f32 out[3];
    seen(in, vision, out);
    return fromLinear(out, color);
}

u32 assistColorVision(u32 color, ColorVision vision) {
    if (vision == ColorVision::Normal || vision == ColorVision::Grayscale) return color;
    const f32 in[3] = {toLinear(color, 0), toLinear(color, 1), toLinear(color, 2)};
    f32 out[3];
    seen(in, vision, out);
    const f32 lost[3] = {in[0] - out[0], in[1] - out[1], in[2] - out[2]};
    if (vision == ColorVision::Tritanopia) out[0] = in[0] + 0.7f * lost[2], out[1] = in[1] + 0.7f * lost[2], out[2] = in[2];
    else out[0] = in[0], out[1] = in[1] + 0.7f * lost[0], out[2] = in[2] + 0.7f * lost[0];
    return fromLinear(out, color);
}

void appendPlainText(std::string& out, std::string_view text) {
    for (size_t i = 0; i < text.size(); ++i) {
        const size_t close = text[i] == '<' ? text.find('>', i) : std::string_view::npos;
        if (close == std::string_view::npos) {
            out += text[i];
            continue;
        }
        const std::string_view tag = text.substr(i + 1, close - i - 1);
        const bool number = !tag.empty() && std::all_of(tag.begin() + (tag[0] == '/' ? 1 : 0), tag.end(), [](char c) { return c >= '0' && c <= '9'; });
        const auto starts = [&](std::string_view word) { return tag.substr(0, word.size()) == word; };
        if (starts("cap:")) out += tag.substr(4);
        else if (!number && !starts("img:") && !starts("link:") && !starts("ruby:") && !starts("wait:") && tag != "/link" && tag != "/ruby") { // only a "<"
            out += text[i];
            continue;
        }
        i = close;
    }
}

} // namespace mkui
