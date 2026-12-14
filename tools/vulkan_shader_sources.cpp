#include "../runtime/src/gx/vulkan_gx_shaders.h"
#include "gc/sha256.h"

#include <charconv>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <string_view>
#include <unordered_set>

namespace {
using namespace ssne::gx;
#include "../runtime/src/gx/shader_setups.inc"

bool parse_hex(std::string_view text, std::string& key) {
    if (text.empty() || text.size() % 2) return false;
    key.resize(text.size() / 2);
    for (size_t i = 0; i < key.size(); ++i) {
        const auto* start = text.data() + i * 2;
        unsigned value = 0;
        const auto parsed = std::from_chars(start, start + 2, value, 16);
        if (parsed.ec != std::errc{} || parsed.ptr != start + 2) return false;
        key[i] = char(value);
    }
    return true;
}
}

int main(int argc, char** argv) {
    if (argc != 2) {
        std::fprintf(stderr, "Usage: vulkan_shader_sources <output-directory>\n");
        return 2;
    }
    try {
        const auto output = std::filesystem::u8path(argv[1]);
        std::filesystem::create_directories(output);
        std::unordered_set<std::string> exported;
        auto write = [&](const std::string& source, std::string_view extension) {
            gc::Sha256 digest;
            digest.update(source.data(), source.size());
            const auto key = gc::Sha256::hex(digest.finish());
            if (!exported.emplace(key).second) return;
            std::ofstream file(output / (key + std::string(extension)), std::ios::binary);
            if (!(file << source)) throw std::runtime_error("Cannot export the generated Vulkan shader");
        };
        // Keep Vulkan-specific coverage out of OpenGL's startup shader list.
        constexpr std::string_view extra =
#include "vulkan_extra_setups.inc"
            ;
        const auto all_setups = std::string(kShippedSetups) + std::string(extra);
        auto setups = std::string_view(all_setups);
        setups.remove_prefix(setups.find('\n') + 1);
        while (!setups.empty()) {
            const auto newline = setups.find('\n');
            const auto line = setups.substr(0, newline);
            setups.remove_prefix(newline == std::string_view::npos ? setups.size() : newline + 1);
            GpuState state{};
            int texture_coordinates = 0;
            bool snap_depth = false;
            std::string key;
            if (!parse_hex(line, key) ||
                !decode_program_key(key, state.cfg, texture_coordinates, snap_depth, state.vcfg))
                throw std::runtime_error("Invalid entry in the shipped GX shader setups");
            auto source = vulkan::draw_shaders(state, unsigned(texture_coordinates), snap_depth);
            write(source.vertex, ".vert");
            write(source.fragment, ".frag");
        }
        const auto copy = vulkan::copy_reinterpret_shaders();
        write(copy.vertex, ".vert");
        write(copy.fragment, ".frag");
        write(vulkan::wide_angle_fragment_shader(), ".frag");
        write(vulkan::fxaa_fragment_shader(), ".frag");
        std::printf("Exported %zu unique Vulkan shader stages\n", exported.size());
        return 0;
    } catch (const std::exception& error) {
        std::fprintf(stderr, "%s\n", error.what());
        return 1;
    }
}
