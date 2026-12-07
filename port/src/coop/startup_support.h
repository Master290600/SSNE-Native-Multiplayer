#pragma once
#include <filesystem>
#include <fstream>
#include <string>
#include <string_view>

#include "gc/native_path.h"

namespace port::startup {
inline bool valid_hd_edition(std::string_view edition) {
    return edition.size() == 32 && edition.find_first_not_of("0123456789abcdef") == std::string_view::npos;
}

struct InstalledHdSettings {
    std::string edition;
    bool memory_saver = false;
};

inline InstalledHdSettings read_hd_settings(const std::filesystem::path& install_root) {
    constexpr std::string_view edition_key = "hd_edition=";
    constexpr std::string_view memory_saver_key = "hd_memory_saver=";
    std::ifstream config(gc::native_path(install_root / "launcher.ini"));
    InstalledHdSettings settings;
    for (std::string line; std::getline(config, line);) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        const std::string_view entry = line;
        if (entry.starts_with(edition_key)) settings.edition = entry.substr(edition_key.size());
        else if (entry.starts_with(memory_saver_key)) settings.memory_saver = entry.substr(memory_saver_key.size()) == "1";
    }
    if (!valid_hd_edition(settings.edition)) settings.edition.clear();
    return settings;
}

inline std::string data_directory(const std::string& base, const std::string& explicit_path) {
    if (!explicit_path.empty()) return explicit_path;
    for (const auto& candidate : {std::filesystem::u8path(base)/"game_data",
                                  std::filesystem::u8path(base)/".."/"game_data"}) {
        std::error_code ec;
        if (std::filesystem::is_regular_file(candidate/"sys"/"main.dol",ec))
            return candidate.lexically_normal().string();
    }
    return (std::filesystem::u8path(base)/"game_data").string();
}
// UI rendering needs its own bound even when the game clock has not started,
// has stopped on an error, or is paused. Never depend only on driver vsync.
inline int presentation_limit(int requested, bool background, bool idle) {
    if (background || idle) return requested > 0 ? (requested < 30 ? requested : 30) : 30;
    return requested;
}
}
