#pragma once
#include "world_state.h"
#include "ssne/combat_hud.h"
#include <bit>
#include <limits>

namespace port::coop {

inline constexpr auto combat_hud_field = "Session.CombatHud";
inline constexpr auto combat_hud_weapons = "Session.CombatHud.Weapons";
inline constexpr unsigned combat_hud_words = 6;

inline void write_combat_hud(Properties& mission) {
    const auto events = ssne::combat_hud::authority.recent();
    if (events.empty()) return;
    std::vector<int64_t> rows;
    std::vector<int64_t> weapons;
    rows.reserve(events.size() * combat_hud_words);
    weapons.reserve(events.size());
    for (const auto& event : events) {
        rows.push_back(int64_t(event.sequence));
        rows.push_back(int64_t(event.player | (event.enemy << 3) | (unsigned(event.kill) << 9)));
        rows.push_back(std::bit_cast<uint32_t>(event.damage));
        for (const auto coordinate : event.position) rows.push_back(std::bit_cast<uint32_t>(coordinate));
        weapons.push_back(int64_t(event.weapon));
    }
    mission[combat_hud_field] = std::move(rows);
    mission[combat_hud_weapons] = std::move(weapons);
}

inline void read_combat_hud(const WorldState& world) {
    const auto field = world.mission.find(combat_hud_field);
    if (field == world.mission.end()) {
        ssne::combat_hud::replica.receive(world.epoch, {});
        return;
    }
    const auto* rows = std::get_if<std::vector<int64_t>>(&field->second);
    if (!rows || rows->size() % combat_hud_words ||
        rows->size() > combat_hud_words * ssne::combat_hud::history_limit) return;
    const auto weapon_field = world.mission.find(combat_hud_weapons);
    const auto* weapons = weapon_field == world.mission.end() ? nullptr :
        std::get_if<std::vector<int64_t>>(&weapon_field->second);
    if (weapons && weapons->size() != rows->size() / combat_hud_words) weapons = nullptr;
    std::vector<ssne::combat_hud::Event> batch;
    batch.reserve(rows->size() / combat_hud_words);
    for (size_t i = 0; i < rows->size(); i += combat_hud_words) {
        const auto sequence = (*rows)[i], attributes = (*rows)[i + 1];
        if (sequence <= 0 || (!batch.empty() && uint64_t(sequence) <= batch.back().sequence) ||
            attributes < 0 || attributes >= 1024) return;
        for (size_t j = i + 2; j < i + combat_hud_words; ++j)
            if ((*rows)[j] < 0 || (*rows)[j] > std::numeric_limits<uint32_t>::max()) return;
        ssne::combat_hud::Event event;
        event.sequence = uint64_t(sequence);
        event.player = unsigned(attributes & 7);
        event.enemy = unsigned(attributes >> 3) & 63;
        event.kill = (attributes & 512) != 0;
        if (weapons) {
            const auto weapon = (*weapons)[i / combat_hud_words];
            if (weapon >= 0 && weapon <= int64_t(ssne::combat_hud::Weapon::HandGrenade))
                event.weapon = ssne::combat_hud::Weapon(weapon);
        }
        event.damage = std::bit_cast<float>(uint32_t((*rows)[i + 2]));
        for (size_t axis = 0; axis < 3; ++axis)
            event.position[axis] = std::bit_cast<float>(uint32_t((*rows)[i + 3 + axis]));
        if (!ssne::combat_hud::valid(event)) return;
        batch.push_back(event);
    }
    ssne::combat_hud::replica.receive(world.epoch, batch);
}

}
