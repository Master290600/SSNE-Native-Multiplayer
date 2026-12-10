#pragma once

#include "../../launcher/src/update_menu_status.h"
#include "game_view_geometry.h"

#include <SDL.h>
#include <imgui.h>

#include <algorithm>
#include <string>
#include <string_view>

namespace port {
class MenuUpdateBanner {
public:
    void configure(const char* path, const char* installed, const char* repository,
                   const char* skip_version) {
        const std::string_view repo(repository);
        const auto slash = repo.find('/');
        if (slash == std::string_view::npos || slash == 0 || slash + 1 == repo.size() ||
            repo.find('/', slash + 1) != std::string_view::npos ||
            repo.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_./-") !=
                std::string_view::npos || !display_version(installed)) return;
        path_ = std::filesystem::u8path(path);
        installed_ = installed;
        ignored_ = skip_version;
        official_page_ = "https://github.com/" + std::string(repo) + "/releases/latest";
        const char* managed = SDL_getenv("RECOMPLAUNCHER");
        managed_ = managed && std::string_view(managed) == "1";
    }

    bool configured() const { return !path_.empty(); }
    bool active() const { return visible_; }

    void draw(ImDrawList& draw, const GameViewRect& image, unsigned language, bool main_menu) {
        visible_ = main_menu && !path_.empty() && image.width >= 300.f && image.height >= 160.f;
        if (!visible_) { pressed_ = false; return; }
        const uint64_t now = SDL_GetTicks64();
        if (now >= next_read_) {
            next_read_ = now + 1000;
            if (const auto status = launcher::update_menu::read(path_)) {
                if (status->installed == installed_ && status->available != installed_ &&
                    status->available != ignored_ && display_version(status->available))
                    available_ = status->available;
                else
                    available_.clear();
            }
        }
        if (available_.empty()) { visible_ = false; pressed_ = false; return; }

        const auto& text = messages[language < 3 ? language : 0];
        const std::string version = "v" + available_ + text.separator + "v" + installed_;
        const char* action = managed_ ? text.managed_action : text.action;
        const float scale = std::clamp(image.height / 600.f, .75f, 1.65f);
        ImFont* font = ImGui::GetFont();
        float title_font = 21.f * scale, body_font = 14.f * scale;
        auto measure = [&](float size, const char* label) {
            return font->CalcTextSizeA(size, 100000.f, 0.f, label).x;
        };
        const float pad = 12.f * scale, margin = 14.f * scale, spacing = 5.f * scale;
        float content = std::max({measure(title_font, text.title), measure(body_font, version.c_str()),
                                  measure(body_font, action)});
        const float fit = std::min(1.f, (image.width - 2.f * (pad + margin)) / content);
        title_font *= fit;
        body_font *= fit;
        const float width = content * fit + 2.f * pad;
        const float height = 2.f * pad + title_font + 2.f * body_font + 2.f * spacing;
        maximum_ = ImVec2(image.x + image.width - margin, image.y + margin + height);
        minimum_ = ImVec2(maximum_.x - width, image.y + margin);

        const ImVec2 cursor = ImGui::GetIO().MousePos;
        const bool hover = contains(cursor.x, cursor.y);
        const ImU32 accent = hover ? IM_COL32(255, 213, 122, 255) : IM_COL32(244, 179, 69, 255);
        draw.AddRectFilled(ImVec2(minimum_.x + 2.f, minimum_.y + 3.f),
                           ImVec2(maximum_.x + 2.f, maximum_.y + 3.f), IM_COL32(0, 0, 0, 138), 3.f);
        draw.AddRectFilled(minimum_, maximum_, hover ? IM_COL32(62, 42, 17, 249) : IM_COL32(46, 31, 14, 244), 3.f);
        draw.AddRectFilled(minimum_, ImVec2(minimum_.x + 3.f, maximum_.y), accent, 3.f);
        draw.AddRect(minimum_, maximum_, accent, 3.f);
        auto line = [&](const char* label, float size, float y, ImU32 color) {
            const float x = minimum_.x + (width - measure(size, label)) * .5f;
            draw.AddText(font, size, ImVec2(x, y), color, label);
        };
        const float top = minimum_.y + pad;
        line(text.title, title_font, top, accent);
        line(version.c_str(), body_font, top + title_font + spacing, IM_COL32(255, 246, 225, 255));
        line(action, body_font, top + title_font + body_font + 2.f * spacing, accent);
    }

    // Consume a complete click before the native menu sees it. The optional
    // keyboard shortcut is limited to the main menu while the banner is visible.
    bool handle(const SDL_Event& event, bool main_menu) {
        if (event.type == SDL_MOUSEBUTTONUP && event.button.button == SDL_BUTTON_LEFT && pressed_) {
            pressed_ = false;
            if (main_menu && visible_ && contains(event.button.x, event.button.y)) open();
            return true;
        }
        if (!main_menu || !visible_) return false;
        if (event.type == SDL_MOUSEBUTTONDOWN && event.button.button == SDL_BUTTON_LEFT &&
            contains(event.button.x, event.button.y)) {
            pressed_ = true;
            return true;
        }
        if (event.type == SDL_KEYDOWN && event.key.keysym.scancode == SDL_SCANCODE_TAB &&
            !(event.key.keysym.mod & (KMOD_SHIFT | KMOD_CTRL | KMOD_ALT | KMOD_GUI))) {
            if (!event.key.repeat) open();
            return true;
        }
        return false;
    }

private:
    struct Labels { const char* title; const char* separator; const char* action; const char* managed_action; };
    static constexpr Labels messages[] = {
        {"Update available", " available  |  Installed ", "Click or press Tab for details",
         "Click or press Tab  |  Update via RecompLauncher"},
        {"Update verfügbar", " verfügbar  |  Installiert ", "Klicken oder Tab für Details",
         "Klicken oder Tab  |  Update über RecompLauncher"},
        {"Mise à jour disponible", " disponible  |  Installée ", "Clic ou Tab pour les détails",
         "Clic ou Tab  |  Mise à jour via RecompLauncher"}
    };

    static bool display_version(std::string_view version) {
        return !version.empty() && version.size() <= 32 && version.front() >= '0' && version.front() <= '9' &&
               version.find_first_not_of("0123456789.-beta") == std::string_view::npos;
    }

    bool contains(float x, float y) const {
        return x >= minimum_.x && x < maximum_.x && y >= minimum_.y && y < maximum_.y;
    }

    void open() {
        const uint64_t now = SDL_GetTicks64();
        if (last_open_ && now - last_open_ < 750) return;
        last_open_ = now;
        if (SDL_OpenURL(official_page_.c_str()) != 0)
            SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION, "Could not open release page: %s", SDL_GetError());
    }

    std::filesystem::path path_;
    std::string installed_, ignored_, available_, official_page_;
    ImVec2 minimum_, maximum_;
    uint64_t next_read_ = 0, last_open_ = 0;
    bool managed_ = false, visible_ = false, pressed_ = false;
};
}
