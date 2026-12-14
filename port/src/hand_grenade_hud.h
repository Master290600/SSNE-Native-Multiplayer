#pragma once

#include <imgui.h>
#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <string>

#include "crosshair_image.h"
#include "game_view_geometry.h"
#include "presentation_gl.h"
#include "hud_digits.h"

namespace port {

class HandGrenadeHud {
public:
    bool load(const std::filesystem::path& profile, const std::filesystem::path& packaged) {
        CrosshairImage icon;
        std::string error;
        const auto name = std::filesystem::path("ss2-hand-grenade/hud.png");
        if (!load_crosshair_png(profile / name, icon, error) &&
            (packaged.empty() || !load_crosshair_png(packaged / name, icon, error))) return false;

        texture_ = upload_texture_rgba(icon.width, icon.height, icon.rgba.data());
        top_left_ = {float(icon.visible.left) / icon.width, float(icon.visible.top) / icon.height};
        bottom_right_ = {float(icon.visible.right) / icon.width, float(icon.visible.bottom) / icon.height};
        aspect_ = float(icon.visible.width()) / float(icon.visible.height());
        return texture_ != 0;
    }

    void draw(ImDrawList& draw, const GameViewRect& image, bool hud_edges, int ammo) {
        if (ammo < 0 || !image.valid()) return;
        const float s = image.height / 448.f;
        const float right = image.x + (hud_edges ? image.width : .5f * (image.width + image.width / image.wide));
        // The original ammo counter can show five digits beside its icon.
        constexpr float distance_from_ammo_edge = 184.f;
        const ImVec2 icon_center(right - distance_from_ammo_edge * s, image.y + image.height - 40.f * s);
        const float icon_height = 30.f * s;
        const float width = std::clamp(aspect_, .5f, 1.5f) * icon_height;
        if (!draw_icon(draw, icon_center, icon_height,
                       ammo ? IM_COL32_WHITE : IM_COL32(147, 147, 147, 212))) {
            // Generic icon for installations without the optional original files.
            draw.AddCircleFilled({icon_center.x, icon_center.y + 2 * s}, 8.5f * s, IM_COL32(49, 61, 43, 255));
            draw.AddCircle({icon_center.x, icon_center.y + 2 * s}, 8.5f * s, IM_COL32(212, 199, 144, 255));
            draw.AddRectFilled({icon_center.x - 3 * s, icon_center.y - 10 * s},
                               {icon_center.x + 3 * s, icon_center.y - 5 * s}, IM_COL32(212, 199, 144, 255), s);
        }
        const float digit_scale = .60f * s;
        const auto text = std::to_string(ammo);
        const float right_edge = icon_center.x - width * .5f - 4.f * s;
        digits_.draw(draw, {right_edge - HudDigits::width(text, digit_scale), icon_center.y}, text, digit_scale);
    }

    bool draw_icon(ImDrawList& draw, ImVec2 center, float height, ImU32 color) const {
        if (!texture_) return false;
        const float width = std::clamp(aspect_, .5f, 1.5f) * height;
        draw.AddImage(ImTextureID(intptr_t(texture_)),
                      {center.x - width * .5f, center.y - height * .5f},
                      {center.x + width * .5f, center.y + height * .5f},
                      top_left_, bottom_right_, color);
        return true;
    }

    HudDigits& digits() { return digits_; }

    void clear() {
        release_texture(texture_);
        texture_ = 0;
        digits_.clear();
    }

private:
    uint64_t texture_ = 0;
    HudDigits digits_;
    float aspect_ = 1.f;
    ImVec2 top_left_{0, 0}, bottom_right_{1, 1};
};

}
