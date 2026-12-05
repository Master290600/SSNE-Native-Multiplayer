#pragma once

#include <algorithm>
#include <array>
#include <string_view>

namespace port::coop {

struct CampaignStage {
    std::string_view level;
    bool lost = false;
};

inline constexpr std::array<CampaignStage, 42> extended_campaign{{
    {"Rlevel0_1"}, {"Rlevel1_1"}, {"Rlevel1_2"}, {"Rlevel1_3", true},
    {"Rlevel1_4a"}, {"Rlevel1_4b"}, {"Rlevel2_1", true}, {"Rlevel2_2"},
    {"Rlevel2_3", true}, {"Rlevel2_4b"}, {"Rlevel3_1"}, {"Rlevel3_2", true},
    {"Rlevel3_3a"}, {"Rlevel3_3b", true}, {"Rlevel3_4"}, {"Rlevel4_1"},
    {"Rlevel4_3"}, {"Rlevel4_4b"},
    {"Clevel5_1"}, {"Clevel5_3"}, {"Clevel5_4"}, {"Clevel6_1", true},
    {"Clevel6_2"}, {"Clevel7_1"}, {"Clevel7_2"}, {"Clevel8_1", true},
    {"Clevel8_2"}, {"Clevel8_3"}, {"Clevel8_4"},
    {"Alevel9_1"}, {"Alevel9_4", true}, {"Alevel10_2"}, {"Alevel10_3"},
    {"Alevel10_4", true}, {"Alevel11_1"}, {"Alevel11_2"}, {"Alevel11_3"},
    {"Alevel11_4"}, {"Alevel12_1", true}, {"Alevel12_2"}, {"Alevel12_3"},
    {"Alevel12_4"},
}};

inline constexpr char extended_campaign_property[] = "Session.ExtendedCampaign";

inline constexpr bool same_campaign_level(std::string_view a, std::string_view b) {
    const auto lower = [](char c) { return c >= 'A' && c <= 'Z' ? c + ('a' - 'A') : c; };
    return std::ranges::equal(a, b, [=](char x, char y) { return lower(x) == lower(y); });
}

inline constexpr const CampaignStage* extended_campaign_stage(std::string_view level) {
    const auto found = std::ranges::find_if(extended_campaign, [=](const auto& entry) {
        return same_campaign_level(entry.level, level);
    });
    return found == extended_campaign.end() ? nullptr : found;
}

// Keep authored alternate exits. Insert a Lost Level at the normal exit it
// replaces, then turn the Lost Level's own ending into the next stage.
inline constexpr std::string_view extended_campaign_redirect(
    std::string_view current, std::string_view target, bool terminal) {
    const auto stage = extended_campaign_stage(current);
    if (!stage || stage + 1 == extended_campaign.end()) return {};
    const auto& next = stage[1];
    if (stage->lost) return next.level;
    if (next.lost && !terminal && same_campaign_level(target, stage[2].level)) return next.level;
    return {};
}

}
