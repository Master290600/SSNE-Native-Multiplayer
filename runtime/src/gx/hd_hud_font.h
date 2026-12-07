#pragma once

#include <cstdint>
#include <span>
#include <string_view>

namespace ssne::gx::hd {

struct PromptAtlas {
    int width, height, rows;
    uint64_t hash;
    const char* key;
};

// Hash the authored rows. The allocation tail may belong to another packed texture.
inline constexpr PromptAtlas prompt_atlases[] = {
    {512, 256, 164, 0xeb50b9220b08af41ull, "gx1_512x256_c57105702aeec61f.tga"},
    {512, 256, 224, 0x734c4b5cd95780c8ull, "gx1_512x256_afbcfe0d247780c8.tga"},
    {256, 128, 96, 0x3149704704970541ull, "gx1_256x128_95aea659dcd47942.tga"},
};

inline const char* pal_prompt_atlas_key(int w, int h, std::span<const uint32_t> rgba) {
    if (rgba.size() != size_t(w) * h) return nullptr;
    uint64_t hash = 14695981039346656037ull;
    size_t i = 0;
    for (const auto& atlas : prompt_atlases) {
        if (w != atlas.width || h != atlas.height) continue;
        const auto limit = size_t(atlas.rows) * w;
        for (; i < limit; ++i)
            for (int shift = 0; shift < 32; shift += 8)
                hash = (hash ^ ((rgba[i] >> shift) & 255)) * 1099511628211ull;
        if (hash == atlas.hash) return atlas.key;
    }
    return nullptr;
}

inline bool has_repaintable_prompts(std::string_view key) {
    for (const auto& atlas : prompt_atlases)
        if (key == atlas.key) return true;
    return false;
}

} // namespace ssne::gx::hd
