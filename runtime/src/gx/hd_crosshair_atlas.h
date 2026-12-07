#pragma once

#include <algorithm>
#include <cstdint>
#include <span>

namespace ssne::gx::hd {

inline constexpr char hud_crosshair_key[] = "gx1_256x256_3af24256b5f330d6.tga";

inline void clear_pal_uzi_gutter(std::span<uint32_t> rgba, int width) {
    constexpr int atlas_width = 256, uzi_gutter_extent = 66;
    const int scale = width / atlas_width;
    const int cell = uzi_gutter_extent * scale;
    const int last = cell - scale;
    for (int y = 0; y < cell; ++y) {
        auto* row = rgba.data() + size_t(y) * width;
        if (y < scale || y >= last) {
            std::fill_n(row, cell, 0);
        } else {
            std::fill_n(row, scale, 0);
            std::fill_n(row + last, scale, 0);
        }
    }
}

} // namespace ssne::gx::hd
