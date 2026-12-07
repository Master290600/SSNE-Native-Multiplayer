#pragma once

#include "gc/native_path.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <span>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace ssne::gx::hd {
namespace fs = std::filesystem;

// gx1 filenames describe the visible base-level pixels, independently of GX
// memory addresses, palette addresses, and the number of requested mip levels.
inline std::string filename(int w, int h, std::span<const uint32_t> rgba) {
    uint64_t hash = 14695981039346656037ull;
    for (uint32_t pixel : rgba) {
        for (int shift = 0; shift < 32; shift += 8)
            hash = (hash ^ ((pixel >> shift) & 255)) * 1099511628211ull;
    }
    char name[64];
    std::snprintf(name, sizeof(name), "gx1_%dx%d_%016llx.tga", w, h,
                  static_cast<unsigned long long>(hash));
    return name;
}

struct Image {
    int w = 0, h = 0;
    std::vector<uint32_t> rgba;
};

// Uncompressed 32-bit true-color TGA. Accept common row/column origins and
// optional image IDs/footer. The uniform integer scale preserves atlas bounds.
inline bool load(const fs::path& path, int original_w, int original_h, Image& image) {
    std::ifstream file(gc::native_path(path), std::ios::binary | std::ios::ate);
    if (!file) return false;
    const auto size = file.tellg();
    file.seekg(0);
    std::array<unsigned char,18> header{};
    if (!file.read(reinterpret_cast<char*>(header.data()), header.size()) ||
        header[1] != 0 || header[2] != 2 || header[16] != 32 ||
        (header[17] & 0xc0) || (header[17] & 15) != 8) return false;
    const int w = header[12] | header[13] << 8, h = header[14] | header[15] << 8;
    if (original_w <= 0 || original_h <= 0 || w < original_w || h < original_h ||
        w > 4096 || h > 4096 || w % original_w || h % original_h ||
        w / original_w != h / original_h) return false;
    if (size < std::streamoff(18 + header[0] + size_t(w) * h * 4)) return false;
    file.seekg(18 + header[0]);
    Image result{w, h, std::vector<uint32_t>(size_t(w) * h)};
    std::vector<uint8_t> row(size_t(w) * 4);
    for (int y = 0; y < h; ++y) {
        if (!file.read(reinterpret_cast<char*>(row.data()), row.size())) return false;
        auto* output = result.rgba.data() + size_t(header[17] & 0x20 ? y : h - 1 - y) * w;
        for (int x = 0; x < w; ++x) {
            const uint8_t* bgra = row.data() + x * 4;
            output[header[17] & 0x10 ? w - 1 - x : x] = uint32_t(bgra[2]) | uint32_t(bgra[1]) << 8 |
                uint32_t(bgra[0]) << 16 | uint32_t(bgra[3]) << 24;
        }
    }
    image = std::move(result);
    return true;
}


class Pack {
public:
    struct Dimensions { int w, h; };
    void scan(const fs::path& root) {
        root_ = root;
        names_.clear();
        dimensions_.clear();
        std::error_code ec;
        const fs::directory_iterator end;
        for (fs::directory_iterator it(gc::native_path(root), ec); !ec && it != end; it.increment(ec)) {
            const auto u8name = it->path().filename().u8string();
            const std::string name(u8name.begin(), u8name.end());
            unsigned w = 0, h = 0;
            int prefix = 0;
            if (std::sscanf(name.c_str(), "gx1_%4ux%4u_%n", &w, &h, &prefix) != 2 ||
                !prefix || !w || !h || w > 1024 || h > 1024 || name.size() != size_t(prefix) + 20 ||
                !name.ends_with(".tga") || name.find_first_not_of("0123456789abcdef", prefix) != name.size() - 4)
                continue;
            if (!it->is_regular_file(ec)) continue;
            names_.emplace(name, Dimensions{int(w), int(h)});
            dimensions_.insert(w << 16 | h);
        }
    }

    bool might_match(int w, int h) const { return dimensions_.contains(unsigned(w) << 16 | unsigned(h)); }
    bool contains(const std::string& name) const { return names_.contains(name); }
    const auto& entries() const { return names_; }
    const fs::path& directory() const { return root_; }

private:
    fs::path root_;
    std::unordered_map<std::string, Dimensions> names_;
    std::unordered_set<unsigned> dimensions_;
};
} // namespace ssne::gx::hd
