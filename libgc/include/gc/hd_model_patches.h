#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string_view>

namespace gc::hd_models {

struct Patch {
    const char* member;
    const char* label;
    std::size_t patch_size;
    const char* patch_sha;
    std::size_t archive_size;
    const char* archive_sha;
    const char* save_profile = nullptr;
};

inline constexpr Patch arsenal{
    "models/Data.ssg.delta", "arsenal", 8327560,
    "3264aaf1dedcd69d157e4a801d3a3ab9cb9da15a52c356aa7ef2099b7f1a44f7", 8327559,
    "c85c0274f57ac044a0d499df0544d65b393e74991dccd242f6a143d0f24d7abf",
};
inline constexpr Patch weapons{
    "models/Weapons.ssg.delta", "weapons", 7848686,
    "4b1d2efd84de227f1e3530f3cfc39f56daf24db5d3e4172055090653c3254a7e", 7848685,
    "d8c488179613eeb4e4994d5ec78a4caae6b3ebebf98cff8f0bb6b95839bda56a",
};
inline constexpr Patch hands{
    "models/Hands.ssg.delta", "hands", 3763731,
    "61b6f8a5646a7cd50370d90fde286e83455215f1f67e9a336efcab041eb2ed1b", 3763732,
    "7cdcc97c6b424a732e5ac98eb2ddecdd1bda6c39b9246341dfe74a7a333c474a",
};
inline constexpr Patch arsenal_reload{
    arsenal.member, arsenal.label, 8928949,
    "9086d267dc2532f0d8f7b243681e209e3fee39899159bfff5967ccb5fdc9c568", 8928948,
    "d6deffe046282c10d81a80de721ed9c80eb08c5170a09aa7466ec88bc0675dee",
    "arsenal-reload",
};
inline constexpr Patch hands_reload{
    hands.member, hands.label, 4312394,
    "b16d4fcd8652962ced60871970578636c56dc1be58845381fb34d8aa1f660dba", 4312394,
    "05cfee6dade84d67c7733890ed45a99c51ec2918c68a1092b883e923f43c1afe",
    "hands-reload",
};
inline constexpr std::array patches{&arsenal, &weapons, &hands, &arsenal_reload, &hands_reload};

inline const Patch* find(std::string_view member, std::uintmax_t size) {
    for (const auto* patch : patches)
        if (member == patch->member && size == patch->patch_size) return patch;
    return nullptr;
}

} // namespace gc::hd_models
