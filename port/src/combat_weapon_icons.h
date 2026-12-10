#pragma once

#include "ssne/combat_hud.h"
#include <imgui.h>

namespace port {

// Small HUD pictograms drawn in a 44 by 22 unit box.
inline void draw_combat_weapon(ImDrawList& draw, ImVec2 origin, float scale,
                               ssne::combat_hud::Weapon weapon, int alpha) {
    using ssne::combat_hud::Weapon;
    for (const bool shadow : {true, false}) {
        const auto color = shadow ? IM_COL32(0, 0, 0, alpha) : IM_COL32(255, 227, 155, alpha);
        const auto p = [&](float x, float y) {
            return ImVec2(origin.x + x * scale, origin.y + (y + (shadow ? 1.4f : 0.f)) * scale);
        };
        const auto box = [&](float left, float top, float right, float bottom, float rounding = 0.f) {
            draw.AddRectFilled(p(left, top), p(right, bottom), color, rounding * scale);
        };
        const auto line = [&](float x, float y, float to_x, float to_y, float width) {
            draw.AddLine(p(x, y), p(to_x, to_y), color, width * scale);
        };
        const auto circle = [&](float x, float y, float radius) {
            draw.AddCircleFilled(p(x, y), radius * scale, color, 12);
        };
        const auto pistol = [&](float x, float y, float size) {
            box(x, y, x + 24 * size, y + 6 * size, size);
            box(x + 24 * size, y + 2 * size, x + 28 * size, y + 5 * size);
            line(x + 7 * size, y + 4 * size, x + 4 * size, y + 15 * size, 6 * size);
            line(x + 12 * size, y + 6 * size, x + 11 * size, y + 10 * size, 2 * size);
        };
        switch (weapon) {
        case Weapon::Pistol:
            pistol(7, 4, 1.04f);
            break;
        case Weapon::DualPistols:
            pistol(15, 2, .88f);
            pistol(2, 8, .88f);
            break;
        case Weapon::Uzi:
            box(8, 6, 32, 13, 1); box(31, 8, 41, 11); box(11, 6, 13, 3);
            line(17, 12, 15, 20, 5); line(24, 12, 26, 19, 3); line(6, 8, 2, 12, 2);
            break;
        case Weapon::Shotgun:
            box(12, 7, 42, 10); box(12, 11, 42, 13); box(13, 9, 25, 14, 1);
            line(15, 10, 4, 17, 5); box(27, 12, 36, 15, 1);
            break;
        case Weapon::Minigun:
            box(4, 7, 18, 15, 2); box(16, 5, 20, 17, 1); box(37, 5, 40, 17);
            box(20, 6, 41, 8); box(20, 10, 42, 12); box(20, 14, 41, 16);
            line(7, 8, 5, 3, 2); line(5, 3, 15, 3, 2);
            break;
        case Weapon::Chainsaw:
            box(3, 6, 18, 17, 2); draw.AddRect(p(6, 2), p(14, 8), color, 1.f * scale);
            box(17, 9, 42, 14, 2);
            for (int x = 20; x < 42; x += 4) line(float(x), 14, float(x - 1), 16, 1.4f);
            break;
        case Weapon::GrenadeLauncher:
            box(9, 8, 42, 13, 1); box(4, 6, 10, 15, 1); box(35, 7, 39, 14);
            box(17, 11, 29, 17, 3); line(12, 12, 10, 19, 3);
            break;
        case Weapon::RocketLauncher:
            box(6, 7, 39, 14, 1); box(3, 5, 9, 16, 1); box(35, 5, 41, 16, 1);
            line(15, 13, 13, 19, 3); line(25, 13, 25, 18, 2);
            break;
        case Weapon::Flamethrower:
            box(5, 10, 28, 17, 3); box(20, 7, 37, 11); box(33, 6, 37, 12);
            draw.AddTriangleFilled(p(39, 11), p(43, 4), p(44, 11), color);
            line(24, 15, 23, 20, 2);
            break;
        case Weapon::Sniper:
            box(13, 9, 43, 11); box(10, 10, 24, 13, 1); box(17, 4, 30, 7, 1);
            line(19, 6, 19, 9, 1.4f); line(27, 6, 27, 9, 1.4f);
            line(12, 11, 3, 15, 5); line(17, 12, 15, 17, 2);
            break;
        case Weapon::SirianGun:
            box(7, 7, 30, 15, 2); box(27, 7, 39, 9); box(27, 13, 39, 15);
            line(26, 8, 33, 4, 2); line(26, 14, 33, 18, 2); circle(41, 11, 2);
            break;
        case Weapon::Cannon:
            draw.AddQuadFilled(p(4, 9), p(38, 6), p(38, 16), p(4, 13), color);
            box(35, 5, 41, 17, 1); circle(18, 16, 3.5f);
            break;
        case Weapon::SeriousBomb:
            circle(21, 13, 7); box(18, 5, 24, 9, 1);
            line(22, 6, 25, 3, 1.6f); line(25, 3, 29, 3, 1.4f);
            circle(30, 3, 1.25f);
            break;
        case Weapon::HandGrenade:
            box(15, 7, 28, 19, 4); box(18, 4, 26, 8, 1);
            draw.AddCircle(p(27, 5), 2.8f * scale, color, 10, 1.1f * scale);
            break;
        case Weapon::Unknown:
            draw.AddCircle(p(22, 11), 5.f * scale, color, 12, 1.5f * scale);
            line(13, 11, 18, 11, 1.4f); line(26, 11, 31, 11, 1.4f);
            line(22, 2, 22, 7, 1.4f); line(22, 15, 22, 20, 1.4f);
            break;
        }
    }
}

}
