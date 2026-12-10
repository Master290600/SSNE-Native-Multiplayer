#pragma once

#include <filesystem>

namespace ssne {
// Load the player's locally converted Serious Sam 2 model before the game starts.
bool configure_hand_grenade_model(const std::filesystem::path& profile);
} // namespace ssne
