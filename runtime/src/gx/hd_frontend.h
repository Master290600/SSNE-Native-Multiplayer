#pragma once

#include <cstdint>
#include <span>

namespace ssne::gx::hd {

inline constexpr char menu_background_key[] = "gx1_256x256_01073eb5a8ae66c2.tga";
// Dedicated optional slot for the authored background while NETRICSA is drawn.
inline constexpr char netricsa_background_key[] = "gx1_256x256_6111345eecff1a76.tga";
inline constexpr char frontend_sheet_key[] = "gx1_1024x512_f32977db409c67fc.tga";

inline bool is_pal_frontend_sheet(int w, int h, std::span<const uint32_t> rgba) {
    // The guest atlas allocation extends past the authored sprite rows.
    // Hash only the well-defined prefix so unrelated allocation bytes cannot change its identity.
    constexpr int width = 1024, height = 512, prefix_rows = 328;
    if (w != width || h != height || rgba.size() != width * height) return false;
    uint64_t hash = 14695981039346656037ull;
    for (const uint32_t pixel : rgba.first(width * prefix_rows))
        for (int shift = 0; shift < 32; shift += 8)
            hash = (hash ^ ((pixel >> shift) & 255)) * 1099511628211ull;
    return hash == 0xf32977db409c67fcull;
}

} // namespace ssne::gx::hd
