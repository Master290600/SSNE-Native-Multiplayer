#pragma once

#include <algorithm>

#include <imgui.h>

#include "game_view_geometry.h"
#include "ssne/native_weapon_wheel.h"

namespace port {

inline constexpr float weapon_wheel_cursor_radius = 10.5f;

struct MouseWeaponWheel {
    bool holding = false;
    bool opened = false;
    bool closing = false;
    bool suppress_left = false;
    int hovered = -1;
    int clicked_weapon = -1;
    ImVec2 cursor_uv{.5f, .5f};

    bool owns() const { return holding || closing; }
    bool visible(const ssne::NativeWeaponWheelView& wheel) const {
        return holding && wheel.open && opened;
    }

    void begin() {
        holding = true;
        opened = closing = false;
        hovered = clicked_weapon = -1;
        cursor_uv = {.5f, .5f};
    }

    ImVec2 cursor(const GameViewRect& view) const {
        return {view.x + cursor_uv.x * view.width, view.y + cursor_uv.y * view.height};
    }

    void move(const GameViewRect& view, float dx, float dy) {
        if (!view.valid()) return;
        cursor_uv.x = std::clamp(cursor_uv.x + dx / view.width, 0.f, 1.f);
        cursor_uv.y = std::clamp(cursor_uv.y + dy / view.height, 0.f, 1.f);
    }

    static ImVec2 center(const GameViewRect& image, const ssne::NativeWeaponWheelEntry& slot) {
        const float scale = image.height / 480.f;
        return {image.x + image.width * .5f + slot.x * scale,
                image.y + image.height * .5f + slot.y * scale};
    }

    static float radius(const GameViewRect& image, const ssne::NativeWeaponWheelEntry& slot) {
        return slot.radius * image.height / 480.f;
    }

    int hit(const GameViewRect& image, const ssne::NativeWeaponWheelView& wheel) const {
        if (!image.valid()) return -1;
        const auto point = cursor(image);
        int selected = -1;
        float hit_distance = 1.f;
        for (const auto& slot : wheel.entries) {
            const auto r = radius(image, slot);
            if (!slot.selectable || !(r > 0.f)) continue;
            const auto c = center(image, slot);
            const float dx = (point.x - c.x) / r, dy = (point.y - c.y) / r;
            const float distance = dx * dx + dy * dy;
            if (distance <= hit_distance) {
                hit_distance = distance;
                selected = slot.weapon;
            }
        }
        return selected;
    }

    void draw(ImDrawList& draw, const GameViewRect& image,
              const ssne::NativeWeaponWheelView& wheel) const {
        if (!image.valid() || !visible(wheel)) return;
        draw.PushClipRect({image.x, image.y}, {image.x + image.width, image.y + image.height}, true);
        const auto point = cursor(image);
        constexpr auto purple = IM_COL32(133, 63, 225, 175);
        constexpr auto glow = IM_COL32(170, 95, 255, 92);
        constexpr auto bright = IM_COL32(242, 208, 255, 255);
        constexpr float r = weapon_wheel_cursor_radius;
        if (hovered >= 0) {
            const auto slot = std::find_if(wheel.entries.begin(), wheel.entries.end(),
                                           [&](const auto& entry) { return entry.weapon == hovered; });
            if (slot != wheel.entries.end()) {
                const auto c = center(image, *slot);
                const auto outer = radius(image, *slot);
                draw.AddCircle(c, outer + 1.5f, glow, 56, 2.4f);
                draw.AddCircle(c, outer - .5f, IM_COL32(210, 156, 255, 190), 56, 1.35f);
            }
            draw.AddCircle(point, r + 2.7f, glow, 32, 3.2f);
            draw.AddCircle(point, r, bright, 32, 1.8f);
        } else {
            draw.AddCircle(point, r + 1.2f, IM_COL32(23, 12, 35, 155), 32, 2.6f);
            draw.AddCircle(point, r, purple, 32, 2.1f);
            draw.AddCircle(point, r - .65f, IM_COL32(224, 172, 253, 235), 32, 1.f);
        }
        draw.PopClipRect();
    }
};

} // namespace port
