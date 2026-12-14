#pragma once

#include "presentation_texture.h"
#include "ssne/hand_grenade_hud_atlas.h"
#include <imgui.h>
#include <string_view>

namespace port {

class HudDigits {
public:
    static float width(std::string_view text, float scale) {
        float result = 0.f;
        for (char digit : text) {
            const auto& cell = ssne::hand_grenade_digit_rects[digit - '0'];
            result += (cell.right - cell.left) * scale;
        }
        return result;
    }

    bool draw(ImDrawList& draw, ImVec2 left_center, std::string_view text, float scale,
              ImU32 color = IM_COL32_WHITE) {
        constexpr float atlas_width = ssne::hand_grenade_digit_atlas_width;
        constexpr float atlas_height = ssne::hand_grenade_digit_atlas_height;
        // The HD sheet uses identical normalized PAL cells. Keep both
        // handles for live F12 changes, including while a frame is in flight.
        const bool hd = ssne::hud_hd_digits_enabled();
        if (hd && !hd_checked_) {
            hd_checked_ = true;
            int w=0,h=0;
            std::vector<uint32_t> pixels;
            if (ssne::load_hd_digits(w,h,pixels))
                hd_texture_ = upload_texture_rgba(w,h,pixels.data());
        }
        if (!(hd && hd_texture_) && !texture_) {
            if (const auto atlas = ssne::hand_grenade_digit_atlas())
                texture_ = upload_texture_rgba(int(atlas_width), int(atlas_height), atlas->data());
        }
        const auto sheet = hd && hd_texture_ ? hd_texture_ : texture_;
        if (!sheet) return false;
        auto x = left_center.x;
        for (char digit : text) {
            const auto& cell = ssne::hand_grenade_digit_rects[digit - '0'];
            const float digit_width = (cell.right - cell.left) * scale;
            const float digit_height = (cell.bottom - cell.top) * scale;
            const float y = left_center.y - digit_height * .5f;
            draw.AddImage(ImTextureID(intptr_t(sheet)), {x, y}, {x + digit_width, y + digit_height},
                          {(cell.left + .5f) / atlas_width, (cell.top + .5f) / atlas_height},
                          {(cell.right - .5f) / atlas_width, (cell.bottom - .5f) / atlas_height}, color);
            x += digit_width;
        }
        return true;
    }

    void clear() {
        release_texture(hd_texture_);
        hd_texture_=0;
        hd_checked_=false;
        release_texture(texture_);
        texture_ = 0;
    }

private:
    uint64_t texture_ = 0, hd_texture_ = 0;
    bool hd_checked_ = false;
};

}
