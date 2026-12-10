#pragma once
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <string>

namespace port::coop::profile_gameplay_extras {
inline constexpr uint32_t no_profile = UINT32_MAX;

inline std::filesystem::path file(const std::string& card, uint32_t id) {
    if (card.empty() || card == "-" || id == no_profile) return {};
    return std::filesystem::u8path(card + ".profile-" + std::to_string(id) + ".gameplay-extras");
}

struct Settings {
    bool hand_grenades = true;
    bool sprint = false;
    bool mirrored_levels = false;
    bool regeneration = false;
    unsigned enemies = 1, capacity = 0, pickups = 1;
};

inline Settings read(const std::filesystem::path& path) {
    Settings settings;
    if (path.empty()) return settings;
    std::ifstream input(path);
    std::string tag;
    int grenades = 1, sprint = 0, mirrored_levels = 0;
    if (!(input >> tag >> grenades) || tag != "SSNE-GAMEPLAY-1" ||
        (grenades != 0 && grenades != 1)) return settings;
    settings.hand_grenades = grenades != 0;
    // Optional trailing fields keep original one- and two-toggle profiles valid.
    if (!(input >> sprint) || (sprint != 0 && sprint != 1)) return settings;
    settings.sprint = sprint != 0;
    if (input >> mirrored_levels && (mirrored_levels == 0 || mirrored_levels == 1))
        settings.mirrored_levels = mirrored_levels != 0;
    int regeneration = 0;
    unsigned enemies = 1, capacity = 0, pickups = 1;
    if (input >> regeneration && (regeneration == 0 || regeneration == 1))
        settings.regeneration = regeneration != 0;
    if (input >> enemies && (enemies == 1 || enemies == 2 || enemies == 3 || enemies == 5))
        settings.enemies = enemies;
    if (input >> capacity && capacity <= 5) settings.capacity = capacity;
    if (input >> pickups && pickups >= 1 && pickups <= 5) settings.pickups = pickups;
    return settings;
}

inline bool hand_grenades(const std::filesystem::path& path) {
    return read(path).hand_grenades;
}

inline bool sprint(const std::filesystem::path& path) {
    return read(path).sprint;
}

inline bool mirrored_levels(const std::filesystem::path& path) {
    return read(path).mirrored_levels;
}

inline bool save(const std::filesystem::path& path, const Settings& settings) {
    if (path.empty()) return false;
    auto pending = path;
    pending += ".pending";
    std::ofstream output(pending, std::ios::trunc);
    output << "SSNE-GAMEPLAY-1\n" << int(settings.hand_grenades) << ' ' << int(settings.sprint)
           << ' ' << int(settings.mirrored_levels) << ' ' << int(settings.regeneration)
           << ' ' << settings.enemies << ' ' << settings.capacity << ' ' << settings.pickups << '\n';
    output.close();
    if (!output) return false;
    std::error_code error;
    std::filesystem::rename(pending, path, error);
    return !error;
}

inline bool save(const std::filesystem::path& path, bool enabled, bool sprint_enabled,
                 bool mirrored_levels_enabled) {
    auto settings = read(path);
    settings.hand_grenades = enabled;
    settings.sprint = sprint_enabled;
    settings.mirrored_levels = mirrored_levels_enabled;
    return save(path, settings);
}

inline bool save(const std::filesystem::path& path, bool enabled, bool sprint_enabled) {
    return save(path, enabled, sprint_enabled, mirrored_levels(path));
}

inline bool save(const std::filesystem::path& path, bool enabled) {
    const auto settings = read(path);
    return save(path, enabled, settings.sprint, settings.mirrored_levels);
}
}
