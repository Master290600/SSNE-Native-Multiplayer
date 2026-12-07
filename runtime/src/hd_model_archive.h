#pragma once

#include "gc/hd_model_patches.h"
#include "gc/native_path.h"
#include "gc/sha256.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <vector>

namespace ssne::hd_model {

inline constexpr size_t original_size = 2134145;

inline std::vector<uint8_t> read_exact(const std::filesystem::path& path, size_t size, const char* sha) {
    std::ifstream input(gc::native_path(path), std::ios::binary | std::ios::ate);
    if (!input || input.tellg() != std::streamoff(size)) return {};
    std::vector<uint8_t> bytes(size);
    input.seekg(0);
    if (!input.read(reinterpret_cast<char*>(bytes.data()), size)) return {};
    gc::Sha256 digest;
    digest.update(bytes.data(), bytes.size());
    if (gc::Sha256::hex(digest.finish()) != sha) return {};
    return bytes;
}

inline std::vector<uint8_t> load(const std::filesystem::path& original, const std::filesystem::path& patch_path,
                                 const gc::hd_models::Patch& spec) {
    auto model = read_exact(original, original_size, "24e3a509890def8f7924bea3ab73b3bf592d0f8edc02bc18bcc8f0a193ccb85c");
    if (model.empty()) return {};
    const auto patch = read_exact(patch_path, spec.patch_size, spec.patch_sha);
    constexpr std::array<uint8_t, 8> magic{'S', 'S', 'N', 'E', 'H', 'D', '1', 0};
    if (patch.size() < 20 || !std::equal(magic.begin(), magic.end(), patch.begin())) return {};
    auto word = [&](size_t offset) {
        return uint32_t(patch[offset]) | uint32_t(patch[offset+1]) << 8 |
               uint32_t(patch[offset+2]) << 16 | uint32_t(patch[offset+3]) << 24;
    };
    if (word(8) != original_size || word(12) != spec.archive_size) return {};
    model.resize(spec.archive_size);
    size_t cursor = 20, last = 0;
    for (uint32_t index = 0; index < word(16); ++index) {
        if (patch.size() - cursor < 8) return {};
        const size_t offset = word(cursor), size = word(cursor + 4);
        cursor += 8;
        if (!size || offset < last || offset > model.size() || size > model.size() - offset || size > patch.size() - cursor)
            return {};
        std::copy_n(patch.data() + cursor, size, model.data() + offset);
        cursor += size;
        last = offset + size;
    }
    gc::Sha256 digest;
    digest.update(model.data(), model.size());
    if (cursor != patch.size() || gc::Sha256::hex(digest.finish()) != spec.archive_sha) return {};
    return model;
}

} // namespace ssne::hd_model
