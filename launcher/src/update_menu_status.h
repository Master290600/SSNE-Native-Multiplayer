#pragma once

#include <filesystem>
#include <fstream>
#include <optional>
#include <string>

namespace launcher::update_menu {
inline constexpr char cache_name[] = "menu-update-status";
inline constexpr char format[] = "SSNE-MENU-UPDATE-1";

struct Status {
    std::string installed, available, asset_url, asset_name;
};

inline std::optional<Status> read(const std::filesystem::path& path) {
    std::error_code error;
    if (std::filesystem::file_size(path, error) > 4096 || error) return {};
    std::ifstream input(path);
    std::string marker;
    Status value;
    if (!std::getline(input, marker) || marker != format ||
        !std::getline(input, value.installed) || !std::getline(input, value.available) ||
        !std::getline(input, value.asset_url) || !std::getline(input, value.asset_name)) return {};
    return value;
}
}
