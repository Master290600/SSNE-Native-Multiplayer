// Export authored grenade placements from locally edited PAL campaign maps.
#include "map_document.h"
#include <algorithm>
#include <bit>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <vector>

namespace fs = std::filesystem;
int main(int argc, char** argv) {
    try {
        if (argc != 5) throw std::runtime_error("Usage: export BACKUPS EDITED_LEVELS STOCK_LEVELS HEADER");
        std::vector<fs::path> backups;
        for (const auto& entry : fs::recursive_directory_iterator(argv[1])) {
            if (entry.is_regular_file() && entry.path().extension() == ".ssw")
                backups.push_back(entry.path());
        }
        std::sort(backups.begin(), backups.end());
        std::ofstream out(argv[4]);
        if (!out) throw std::runtime_error("Cannot create placement inventory");
        out << "// Authored PAL campaign grenade placements. See tools/export_campaign_grenades.cpp.\n"
            << "#pragma once\n#include <array>\n#include <cstdint>\n#include <string_view>\n"
            << "namespace campaign_grenades {\n"
            << "struct Placement { std::string_view level; std::array<uint32_t, 12> matrix; };\n"
            << "inline constexpr Placement placements[] = {\n";
        size_t total = 0;
        for (const auto& backup : backups) {
            const auto file = backup.filename();
            const auto level = file.stem().string();
            if (level.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ_0123456789") != std::string::npos)
                throw std::runtime_error("Invalid campaign map name");
            mapedit::Document doc, stock;
            doc.load(fs::path(argv[2]) / file);
            stock.load(fs::path(argv[3]) / file);
            std::vector<size_t> rows;
            for (size_t i = 0; i < doc.objects().size(); ++i)
                if (doc.is_hand_grenade_pickup(i)) rows.push_back(i);
            std::sort(rows.begin(), rows.end(), [&](size_t a, size_t b) {
                return doc.objects()[a].offset < doc.objects()[b].offset;
            });
            if (rows.empty()) throw std::runtime_error("No grenade pickups in " + level);
            for (const auto i : rows) {
                const auto matrix = doc.matrix(i);
                const auto index = stock.add_hand_grenade_pickup({matrix[3], matrix[7], matrix[11]});
                if (stock.matrix(index) != matrix) stock.set_matrix(index, matrix);
                if (!stock.is_hand_grenade_pickup(index)) throw std::runtime_error("Pickup generation failed");
                stock.clear_history();
                out << "    {\"" << level << "\", {";
                for (size_t j = 0; j < matrix.size(); ++j)
                    out << (j ? ", " : "") << "0x" << std::hex << std::bit_cast<uint32_t>(matrix[j]) << "u";
                out << "}},\n" << std::dec;
            }
            total += rows.size();
            std::cout << level << ' ' << rows.size()
                      << (stock.payload() == doc.payload() ? " exact payload" : " regenerated from placements") << '\n';
        }
        out << "};\n} // namespace campaign_grenades\n";
        if (!out) throw std::runtime_error("Could not save placement inventory");
        std::cout << backups.size() << " maps, " << total << " pickups\n";
        return backups.empty() ? 1 : 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
