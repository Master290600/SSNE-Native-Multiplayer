#pragma once

#include "presentation_gl.h"
#include "ssne/hand_grenade_hud_atlas.h"
#include <imgui.h>
#include <string_view>

namespace port {

inline GLuint upload_hud_texture(int width, int height, const void* rgba) {
    GLint previous = 0;
    GLuint texture = 0;
    gl::GetIntegerv(GL_TEXTURE_BINDING_2D, &previous);
    gl::GenTextures(1, &texture);
    gl::BindTexture(GL_TEXTURE_2D, texture);
    gl::TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    gl::TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    gl::TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    gl::TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    gl::TexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, width, height, 0, GL_RGBA, GL_UNSIGNED_BYTE, rgba);
    gl::BindTexture(GL_TEXTURE_2D, GLuint(previous));
    return texture;
}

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
        if (!texture_) {
            if (const auto atlas = ssne::hand_grenade_digit_atlas())
                texture_ = upload_hud_texture(int(atlas_width), int(atlas_height), atlas->data());
        }
        if (!texture_) return false;
        auto x = left_center.x;
        for (char digit : text) {
            const auto& cell = ssne::hand_grenade_digit_rects[digit - '0'];
            const float digit_width = (cell.right - cell.left) * scale;
            const float digit_height = (cell.bottom - cell.top) * scale;
            const float y = left_center.y - digit_height * .5f;
            draw.AddImage(ImTextureID(intptr_t(texture_)), {x, y}, {x + digit_width, y + digit_height},
                          {(cell.left + .5f) / atlas_width, (cell.top + .5f) / atlas_height},
                          {(cell.right - .5f) / atlas_width, (cell.bottom - .5f) / atlas_height}, color);
            x += digit_width;
        }
        return true;
    }

    void clear() {
        if (texture_) gl::DeleteTextures(1, &texture_);
        texture_ = 0;
    }

private:
    GLuint texture_ = 0;
};

}
