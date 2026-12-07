#pragma once

#include "hd_texture_pack.h"

#include <charconv>
#include <string_view>

namespace ssne::gx::hd {

// 0 keeps the generated texture at its full resolution.
inline int parse_upload_scale(std::string_view value) {
    if (value.empty() || value == "0") return 0;
    int scale = 0;
    const auto parsed = std::from_chars(value.data(), value.data() + value.size(), scale);
    if (parsed.ec != std::errc{} || parsed.ptr != value.data() + value.size() ||
        scale < 2 || scale > 16)
        return -1;
    return scale;
}

inline size_t rgba8_mip_bytes(int width, int height) {
    size_t bytes = 0;
    for (;;) {
        bytes += size_t(width) * height * 4;
        if (width == 1 && height == 1) return bytes;
        width = std::max(1, width / 2);
        height = std::max(1, height / 2);
    }
}

// The verified TGA is already a uniform integer multiple of the GX texture.
// Filtering the whole image at another uniform integer scale keeps its UVs.
inline void limit_upload_scale(Image& image, int original_width, int original_height, int max_scale) {
    const int source_scale = image.w / original_width;
    if (max_scale < 2 || source_scale <= max_scale) return;

    Image limited{original_width * max_scale, original_height * max_scale, {}};
    limited.rgba.resize(size_t(limited.w) * limited.h);
    // Both grids share the same integer coordinates: a source texel spans
    // max_scale units, a destination texel spans source_scale units.
    const uint64_t area = uint64_t(source_scale) * source_scale;
    for (int y = 0; y < limited.h; ++y) {
        const int top = y * source_scale, bottom = top + source_scale;
        for (int x = 0; x < limited.w; ++x) {
            const int left = x * source_scale, right = left + source_scale;
            uint64_t alpha = 0, red = 0, green = 0, blue = 0;
            for (int sy = top / max_scale; sy * max_scale < bottom; ++sy) {
                const int dy = std::min(bottom, (sy + 1) * max_scale) - std::max(top, sy * max_scale);
                for (int sx = left / max_scale; sx * max_scale < right; ++sx) {
                    const int dx = std::min(right, (sx + 1) * max_scale) - std::max(left, sx * max_scale);
                    const uint32_t pixel = image.rgba[size_t(sy) * image.w + sx];
                    const uint64_t amount = uint64_t(dx * dy) * (pixel >> 24);
                    alpha += amount;
                    red += amount * (pixel & 255);
                    green += amount * ((pixel >> 8) & 255);
                    blue += amount * ((pixel >> 16) & 255);
                }
            }
            uint32_t rgb = image.rgba[size_t(top / max_scale) * image.w + left / max_scale] & 0x00ffffffu;
            if (alpha) {
                // Weight colours by opacity to keep transparent backgrounds
                // from contaminating fine mask edges in the smaller upload.
                rgb = uint32_t((red + alpha / 2) / alpha) |
                      uint32_t((green + alpha / 2) / alpha) << 8 |
                      uint32_t((blue + alpha / 2) / alpha) << 16;
            }
            limited.rgba[size_t(y) * limited.w + x] = rgb | uint32_t((alpha + area / 2) / area) << 24;
        }
    }
    image = std::move(limited);
}

} // namespace ssne::gx::hd
