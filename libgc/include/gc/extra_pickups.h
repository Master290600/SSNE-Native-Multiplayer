#pragma once

#include <cstdint>

namespace gc::extra_pickups {

// Native custom treasure fields reused by the campaign editor and runtime.
inline constexpr uint32_t type = 54;
inline constexpr uint32_t grenade_marker = 0x4847524Eu; // HGRN
inline constexpr uint32_t hand_grenade_spawn = 0x10001u;
inline constexpr char grenade_model[] = "ordnance/grenadenormal";

} // namespace gc::extra_pickups
