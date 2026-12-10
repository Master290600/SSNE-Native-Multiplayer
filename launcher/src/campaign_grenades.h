#pragma once

#include "campaign_grenade_placements.h"
#include "map_document.h"

#include <algorithm>
#include <bit>
#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <string>
#include <vector>

namespace campaign_grenades {

// The receipt lives with the extracted data so a fresh extraction always gets
// the placements, even when it reuses an existing RecompLauncher profile.
inline void install(const std::filesystem::path& data, const std::filesystem::path& install_dir) {
    namespace fs = std::filesystem;
    const auto receipt = data / "campaign-grenades-v1.done";
    if (fs::is_regular_file(receipt)) return;

    std::ifstream boot(data / "sys/boot.bin", std::ios::binary);
    char disc[8]{};
    if (!boot.read(disc, sizeof(disc)) || std::string_view(disc, 6) != "G3BP9G" || disc[7] != 0)
        return;

    auto first = std::begin(placements);
    const auto end = std::end(placements);
    while (first != end) {
        const auto level = std::string(first->level);
        const auto next = std::find_if(first, end, [&](const auto& row) { return row.level != level; });
        try {
            mapedit::Document doc;
            doc.load(data / "files/Levels" / (level + ".ssw"));
            std::vector<mapedit::Matrix> existing;
            for (size_t i = 0; i < doc.objects().size(); ++i)
                if (doc.is_hand_grenade_pickup(i)) existing.push_back(doc.matrix(i));
            for (auto row = first; row != next; ++row) {
                mapedit::Matrix matrix;
                std::transform(row->matrix.begin(), row->matrix.end(), matrix.begin(),
                               [](uint32_t word) { return std::bit_cast<float>(word); });
                const auto match = std::find(existing.begin(), existing.end(), matrix);
                if (match != existing.end()) {
                    existing.erase(match);
                    continue;
                }
                const auto index = doc.add_hand_grenade_pickup({matrix[3], matrix[7], matrix[11]});
                if (doc.matrix(index) != matrix) doc.set_matrix(index, matrix);
                doc.clear_history();
            }
            if (doc.changed()) doc.save_campaign(data, install_dir, level);
        } catch (const std::exception& e) {
            throw std::runtime_error("Could not install grenade pickups in " + level + ": " + e.what());
        }
        first = next;
    }
    const std::vector<uint8_t> complete{'1', '\n'};
    mapedit::atomic_write(receipt, complete);
}

} // namespace campaign_grenades
