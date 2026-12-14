#pragma once

#include <cmath>
#include "gc/sha256.h"
#include "gx_internal.h"
#include "hd_crosshair_atlas.h"
#include "hd_frontend.h"
#include "hd_texture_levels.h"
#include "hd_texture_upload_scale.h"

namespace ssne::gx::hd {

struct TextureSettings {
    fs::path directory;
    std::string level;
    int upload_scale = 0;
    bool enabled = false;
};

TextureSettings texture_settings();

inline constexpr const char* a9_sky_face_keys[] = {
    "gx1_512x512_935465b26fe8adc8.tga", "gx1_512x512_6f4a54193126d413.tga",
    "gx1_512x512_d7c56072deaa9b84.tga", "gx1_512x512_d3d12b77a3008616.tga",
    "gx1_512x512_bceac47c10dc88ed.tga",
};

inline std::string replacement_key(const Pack& pack, const Texture& texture) {
    if (!pack.might_match(texture.w, texture.h)) return {};
    if (texture.pal_hud_crosshair) return hud_crosshair_key;
    if (texture.hd_prompt_key) return texture.hd_prompt_key;
    if (pack.contains(frontend_sheet_key) && is_pal_frontend_sheet(texture.w, texture.h, texture.rgba))
        return frontend_sheet_key;
    return filename(texture.w, texture.h, texture.rgba);
}

inline constexpr std::string_view elephant_key = "gx1_256x256_0c1d7e8213afbc28.tga";
inline bool elephant_atlas_needs_repair(const std::string& key, const Image& image) {
    if (key != elephant_key || image.w != 1024 || image.h != 1024) return false;
    gc::Sha256 digest;
    digest.update(image.rgba.data(), image.rgba.size() * sizeof(uint32_t));
    return gc::Sha256::hex(digest.finish()) ==
        "76019b552a7c9985b769e5e0d0d9f5d472c422de1b2e04800eb332ea549bc248";
}
inline void repair_elephant_pixels(const Texture& stock, Image& image) {
    const auto channel = [](uint32_t pixel, unsigned shift) { return float((pixel >> shift) & 255); };
    const auto weight = [](float t) {
        t = std::clamp(t, 0.f, 1.f);
        return t * t * (3.f - 2.f * t);
    };

    // Sample stock RGB as straight color, including texels whose material
    // alpha is zero. Keep the HD RGB wherever that edition painted it.
    const float scale = float(stock.w) / image.w;
    std::vector<std::pair<int, float>> columns(image.w);
    for (int x = 0; x < image.w; ++x) {
        const auto src = std::clamp((x + .5f) * scale - .5f, 0.f, float(stock.w - 1));
        columns[x] = {int(src), src - int(src)};
    }
    for (int y = 0; y < image.h; ++y) {
        const auto src_y = std::clamp((y + .5f) * scale - .5f, 0.f, float(stock.h - 1));
        const int iy = int(src_y);
        const float fy = src_y - iy;
        const auto* row = stock.rgba.data() + size_t(iy) * stock.w;
        const auto* below = stock.rgba.data() + size_t(std::min(iy + 1, stock.h - 1)) * stock.w;
        for (int x = 0; x < image.w; ++x) {
            const auto [ix, fx] = columns[x];
            const int right = std::min(ix + 1, stock.w - 1);
            const auto sample = [&](unsigned shift) {
                return std::lerp(std::lerp(channel(row[ix], shift), channel(row[right], shift), fx),
                                 std::lerp(channel(below[ix], shift), channel(below[right], shift), fx), fy);
            };
            const float material = weight((80.f - sample(24)) / 64.f);
            if (material == 0.f) continue;
            auto& target = image.rgba[size_t(y) * image.w + x];
            const auto luminance = [](float r, float g, float b) { return .25f*r + .60f*g + .15f*b; };
            const std::array rgb{sample(0), sample(8), sample(16)};
            const auto original_light = luminance(rgb[0], rgb[1], rgb[2]);
            const auto hd_light = luminance(channel(target, 0), channel(target, 8), channel(target, 16));
            const auto missing_color = weight((.78f - hd_light / std::max(original_light, 1.f)) * 2.f);
            const auto amount = material * missing_color;
            if (amount == 0.f) continue;
            uint32_t repaired = target & 0xff000000u;
            for (unsigned c = 0; c < rgb.size(); ++c) {
                const auto shift = c * 8;
                repaired |= uint32_t(std::lround(std::lerp(channel(target, shift), rgb[c], amount))) << shift;
            }
            target = repaired;
        }
    }
}

} // namespace ssne::gx::hd
