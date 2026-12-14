#pragma once

#include "ssne/combat_hud.h"
#include "hand_grenade_hud.h"
#include "presentation_texture.h"
#include <imgui.h>

namespace port::hud_icons {

// PAL Data.ssg, hud_alpha. The first 12 entries use the native inventory
// order. The extra entry is deserthawk2, not the two Uzis or an ammo icon.
struct Sprite { int x, y, w, h; };
inline constexpr Sprite weapons[] = {
    {273,385,63,24}, {469,238,35,21}, {0,387,63,24}, {0,367,80,21},
    {291,365,82,22}, {271,408,44,25}, {315,405,58,24}, {79,382,72,23},
    {89,358,80,25}, {210,383,64,27}, {210,409,53,21}, {222,315,35,27},
    {270,141,66,21}
};
using ssne::combat_hud::Weapon;
static_assert(unsigned(Weapon::Chainsaw) == 1 && unsigned(Weapon::DualPistols) == std::size(weapons));

// Shared by the shop and kill feed on the UI thread. A frame before the
// game's first HUD draw can have no atlas yet, so retry on the next draw.
inline uint64_t texture = 0;
inline void clear() {
    release_texture(texture);
    texture = 0;
}

inline bool draw(ImDrawList& list, ImVec2 center, ImVec2 box, Sprite cell, ImU32 color) {
    if (!texture) {
        const auto atlas = ssne::original_shop_atlas();
        if (!atlas || atlas->size() < 512 * 512) return false;
        texture = upload_texture_rgba(512, 512, atlas->data());
        if (!texture) return false;
    }
    const float k = .5f * std::min(box.x / cell.w, box.y / cell.h);
    const float x = cell.w * k, y = cell.h * k;
    list.AddImage(ImTextureID(intptr_t(texture)), {center.x - x, center.y - y}, {center.x + x, center.y + y},
                  {(cell.x + .5f) / 512, (cell.y + .5f) / 512},
                  {(cell.x + cell.w - .5f) / 512, (cell.y + cell.h - .5f) / 512}, color);
    return true;
}

inline void draw_weapon(ImDrawList& list, ImVec2 center, ImVec2 box, Weapon weapon,
                        int alpha, const HandGrenadeHud& grenade) {
    const auto color = IM_COL32(255, 255, 255, alpha);
    if (weapon == Weapon::HandGrenade) {
        if (grenade.draw_icon(list, center, box.y, color)) return;
    } else if (weapon >= Weapon::Chainsaw && weapon <= Weapon::DualPistols) {
        if (draw(list, center, box, weapons[unsigned(weapon) - 1], color)) return;
    }
    // Unknown source or unavailable optional art. Never sample a null texture.
    const float s = box.y / 26.f;
    const auto ink = IM_COL32(255, 227, 155, alpha);
    list.AddCircle(center, 6 * s, ink, 16, 1.6f * s);
    for (ImVec2 axis : {ImVec2{1,0}, ImVec2{-1,0}, ImVec2{0,1}, ImVec2{0,-1}})
        list.AddLine({center.x + axis.x * 4 * s, center.y + axis.y * 4 * s},
                     {center.x + axis.x * 10 * s, center.y + axis.y * 10 * s}, ink, 1.5f * s);
}

} // namespace port::hud_icons
