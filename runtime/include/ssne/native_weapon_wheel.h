#pragma once

#include <cstdint>
#include <vector>

namespace ssne {

// Offsets from the center of the original 640 by 480 HUD canvas.
struct NativeWeaponWheelEntry {
    int weapon;
    float x;
    float y;
    float radius;
    bool selectable;
};

struct NativeWeaponWheelView {
    bool available = false;
    bool open = false;
    int equipped = -1;
    std::vector<NativeWeaponWheelEntry> entries;
};

NativeWeaponWheelView native_weapon_wheel_view();
// -1 is an empty hover. Keep ownership through the native X release so the
// original wheel can finish a valid selection or close without changing it.
void set_native_weapon_wheel_pointer(bool owning,int hovered_weapon);

// Guest-thread only. Use -1 to close a remote mouse-owned wheel without a
// selection. The address identifies the actor already validated by the host.
void queue_native_weapon_wheel_target(uint32_t actor,int weapon);

} // namespace ssne
