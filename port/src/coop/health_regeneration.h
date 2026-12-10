#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>

namespace port::coop {

class HealthRegeneration {
    struct Player {
        uint32_t actor = 0;
        float health = 0, cooldown = 0;
    };
    std::array<Player, 8> players_{};

public:
    void reset() { players_ = {}; }

    float step(unsigned slot, uint32_t actor, float health, float seconds) {
        auto& player = players_.at(slot);
        if (!actor || !std::isfinite(health) || health <= 0.f) {
            player = {};
            return health;
        }
        if (actor != player.actor || health < player.health)
            player = {actor, health, 3.f};
        const auto dt = std::isfinite(seconds) ? std::clamp(seconds, 0.f, .1f) : 0.f;
        const auto healing_time = std::max(0.f, dt - player.cooldown);
        player.cooldown = std::max(0.f, player.cooldown - dt);
        player.health = health < 50.f ? std::min(50.f, health + 2.f * healing_time) : health;
        return player.health;
    }
};

}
