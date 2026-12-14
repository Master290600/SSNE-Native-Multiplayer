#pragma once
#include "combat_weapon_icons.h"
#include "game_view_geometry.h"
#include "hud_digits.h"
#include "tactical_ping_math.h"
#include <imgui.h>
#include <string>

namespace port {

inline void draw_damage_number(ImDrawList& draw, HudDigits& digits, ImVec2 center,
                               const std::string& value, float scale, bool kill, int alpha) {
    const float digit_scale = (kill ? 1.04f : .91f) * scale;
    const auto ink = kill ? IM_COL32(255, 246, 232, alpha) : IM_COL32(255, 255, 255, alpha);
    if (digits.draw(draw, {center.x - HudDigits::width(value, digit_scale) * .5f, center.y},
                    value, digit_scale, ink)) return;

    auto* font = ImGui::GetFont();
    const float size = 27.f * digit_scale;
    const float width = font->CalcTextSizeA(size, 1000.f, 0.f, value.c_str()).x;
    const ImVec2 text(center.x - width * .5f, center.y - size * .5f);
    draw.AddText(font, size, {text.x + scale, text.y + 2.5f * scale}, IM_COL32(0, 0, 0, alpha), value.c_str());
    for (const ImVec2 edge : {ImVec2{-1, 0}, ImVec2{1, 0}, ImVec2{0, -1}, ImVec2{0, 1}}) {
        draw.AddText(font, size, {text.x + edge.x * scale, text.y + edge.y * scale},
                     IM_COL32(211, 38, 13, alpha), value.c_str());
    }
    draw.AddText(font, size, text, IM_COL32(255, 223, 40, alpha), value.c_str());
}

inline void draw_kill_row(ImDrawList& draw, const GameViewRect& image,
                          const ssne::combat_hud::Event& event, std::string name,
                          float right, float top, float scale, int alpha, const HandGrenadeHud& grenade) {
    const float icon_width = 64.f * scale, icon_height = 26.f * scale;
    const float gap = 9.f * scale, inset = 12.f * scale;
    const float row_height = 35.f * scale, cut = 7.f * scale;
    const float font_size = 19.f * scale;
    auto* font = ImGui::GetFont();
    const auto measure = [&](std::string_view text) {
        if (text.empty()) return 0.f;
        return font->CalcTextSizeA(font_size, image.width, 0.f, text.data(), text.data() + text.size()).x;
    };

    auto enemy = ssne::mod_type_name(true, event.enemy);
    const float budget = std::min(image.width * .66f, 600.f * scale) - icon_width - 2.f * (gap + inset);
    name = ping_detail::elide_utf8(name, budget * .46f, measure);
    enemy = ping_detail::elide_utf8(enemy, budget - measure(name), measure);

    const float left = right - 2.f * (inset + gap) - measure(name) - icon_width - measure(enemy);
    const float bottom = top + row_height;
    const ImVec2 panel[] = {{left + cut, top}, {right - cut, top}, {right, top + cut},
                           {right, bottom - cut}, {right - cut, bottom}, {left, bottom}, {left, top + cut}};
    draw.AddConvexPolyFilled(panel, 7, IM_COL32(24, 13, 14, alpha * 9 / 10));
    draw.AddPolyline(panel, 7, IM_COL32(18, 8, 6, alpha), ImDrawFlags_Closed, 3.8f * scale);
    draw.AddPolyline(panel, 7, IM_COL32(192, 49, 25, alpha), ImDrawFlags_Closed, 1.7f * scale);
    draw.AddLine({left + cut + 2.f * scale, top + 2.4f * scale},
                 {right - cut - 4.f * scale, top + 2.4f * scale}, IM_COL32(139, 94, 40, alpha), scale);
    draw.AddLine({right - cut, bottom - 2.2f * scale}, {right - cut - 16.f * scale, bottom - 2.2f * scale},
                 IM_COL32(246, 174, 53, alpha), 1.9f * scale);

    const ImVec2 start(left + inset, top + (row_height - font_size) * .5f);
    const ImVec2 icon(start.x + measure(name) + gap, top + (row_height - icon_height) * .5f);
    const ImVec2 end(icon.x + icon_width + gap, start.y);
    const auto text = [&](ImVec2 pos, const std::string& value, ImU32 color) {
        draw.AddText(font, font_size, {pos.x + .7f * scale, pos.y + 1.4f * scale},
                     IM_COL32(3, 0, 0, alpha), value.c_str());
        draw.AddText(font, font_size, pos, color, value.c_str());
    };
    text(start, name, IM_COL32(255, 213, 67, alpha));
    hud_icons::draw_weapon(draw, {icon.x + icon_width * .5f, icon.y + icon_height * .5f},
                           {icon_width, icon_height}, event.weapon, alpha, grenade);
    text(end, enemy, IM_COL32(255, 231, 197, alpha));
}

inline void draw_combat_hud(ImDrawList& draw, const GameViewRect& image,
                            const std::vector<ssne::combat_hud::Event>& events,
                            unsigned local_player, bool numbers, bool feed,
                            const std::array<std::string, 8>& names, HandGrenadeHud& grenade) {
    using namespace ssne::combat_hud;
    const auto now = Clock::now();
    const auto camera = numbers ? ssne::mod_view_camera() : std::nullopt;
    const auto comfort = ssne::gpu_renderer_wide_angle();
    const bool mirror = ssne::mirrored_levels_active();
    const float scale = std::clamp(image.height / 720.f, .65f, 1.85f);
    const float right = image.x + image.width - 22.f * scale;
    float row_y = image.y + 89.f * scale;
    unsigned rows = 0;
    std::array<ping_detail::CaptionRect, history_limit> number_bounds{};
    unsigned drawn_numbers = 0;
    draw.PushClipRect(ImVec2(image.x, image.y), ImVec2(image.x + image.width, image.y + image.height), true);
    for (auto it = events.rbegin(); it != events.rend(); ++it) {
        const auto& event = *it;
        const auto age = now - event.received;
        if (camera && age < number_lifetime && event.player == local_player) {
            const auto projected = ping_detail::project(*camera, event.position, .02f, comfort);
            if (projected && projected->onscreen) {
                const float progress = std::chrono::duration<float>(age) / std::chrono::duration<float>(number_lifetime);
                const int alpha = int(255.f * std::clamp((1.f - progress) * 2.5f, 0.f, 1.f));
                const auto amount = std::to_string(std::max(1, int(std::lround(event.damage))));
                const float u = mirror ? 1.f - projected->u : projected->u;
                const float offset = (event.sequence & 1 ? -14.f : 14.f) * scale;
                ImVec2 center(image.x + u * image.width + offset,
                              image.y + projected->v * image.height - (31.f + progress * 56.f) * scale);
                const float width = HudDigits::width(amount, (event.kill ? 1.04f : .91f) * scale);
                const float height = 34.f * scale;
                ping_detail::CaptionRect rect{center.x - width * .5f, center.y - height * .5f, width, height};
                const auto overlaps = [&] {
                    return std::any_of(number_bounds.begin(), number_bounds.begin() + drawn_numbers,
                        [&](const auto& other) { return ping_detail::caption_overlaps(rect, other, 3.f * scale); });
                };
                while (rect.y >= image.y && overlaps()) {
                    rect.y -= height + 4.f * scale;
                }
                if (rect.y >= image.y && drawn_numbers < number_bounds.size()) {
                    number_bounds[drawn_numbers++] = rect;
                    center.y = rect.y + height * .5f;
                    draw_damage_number(draw, grenade.digits(), center, amount, scale, event.kill, alpha);
                }
            }
        }
        if (feed && event.kill && age < feed_lifetime && rows < 5) {
            const auto& name = names[event.player];
            const int alpha = int(255.f * std::clamp(std::chrono::duration<float>(feed_lifetime - age).count(), 0.f, 1.f));
            draw_kill_row(draw, image, event, name.empty() ? "Sam" : name, right, row_y, scale, alpha, grenade);
            row_y += 40.f * scale;
            ++rows;
        }
    }
    draw.PopClipRect();
}

}
