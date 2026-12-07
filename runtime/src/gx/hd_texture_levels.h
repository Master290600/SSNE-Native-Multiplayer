#pragma once

#include "hd_texture_pack.h"

#include <string_view>

namespace ssne::gx::hd {

// The manifest stem matches the file stem of the disc's level archive.
inline std::string level_name(std::string_view stem) {
    std::string result;
    for (char c : stem) {
        if (c >= 'A' && c <= 'Z') c = char(c - 'A' + 'a');
        if ((c < 'a' || c > 'z') && (c < '0' || c > '9') && c != '_' && c != '-')
            return {};
        result += c;
    }
    return result;
}

class Levels {
public:
    void scan(const Pack& pack) {
        levels_.clear();
        scoped_names_.clear();
        std::error_code error;
        const fs::directory_iterator end;
        for (fs::directory_iterator it(gc::native_path(pack.directory() / "levels"), error);
             !error && it != end; it.increment(error)) {
            const auto& file = it->path();
            if (file.extension() != ".txt" || !it->is_regular_file(error)) continue;
            auto level = level_name(file.stem().string());
            if (level.empty()) continue;
            std::ifstream input(file);
            std::string name;
            while (std::getline(input, name)) {
                if (!name.empty() && name.back() == '\r') name.pop_back();
                if (!pack.contains(name)) continue;
                scoped_names_.insert(name);
                levels_[level].insert(name);
            }
        }
    }

    bool includes(const std::string& level, const std::string& texture) const {
        if (!scoped_names_.contains(texture)) return true;
        if (level.empty()) return false;
        const auto it = levels_.find(level);
        // A pack without metadata for this level retains its legacy behavior.
        return it == levels_.end() || it->second.contains(texture);
    }

private:
    std::unordered_map<std::string, std::unordered_set<std::string>> levels_;
    std::unordered_set<std::string> scoped_names_;
};

} // namespace ssne::gx::hd
