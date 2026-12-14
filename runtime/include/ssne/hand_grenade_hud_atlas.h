#pragma once

#include <array>
#include <cstdint>
#include <memory>
#include <vector>

namespace ssne {

struct HudDigitRect {
    int left, top, right, bottom;
};

inline constexpr int hand_grenade_digit_atlas_width = 512;
inline constexpr int hand_grenade_digit_atlas_height = 256;

// Original PAL color-font glyph bounds, in GX texels.
inline constexpr std::array<HudDigitRect, 10> hand_grenade_digit_rects{{
    {94, 88, 121, 120},   {462, 181, 481, 214}, {1, 142, 26, 174},
    {246, 150, 268, 182}, {352, 139, 378, 172}, {424, 111, 448, 142},
    {61, 113, 87, 145},   {318, 152, 343, 185}, {362, 105, 389, 137},
    {449, 112, 475, 145},
}};

bool hud_hd_digits_enabled();
bool load_hd_digits(int& width, int& height, std::vector<uint32_t>& rgba);

// RGBA8 copy of the validated atlas from the running game, before prompt edits.
std::shared_ptr<const std::vector<uint32_t>> hand_grenade_digit_atlas();
std::shared_ptr<const std::vector<uint32_t>> original_shop_atlas();

} // namespace ssne
