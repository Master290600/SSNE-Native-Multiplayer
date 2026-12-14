#pragma once
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <deque>
#include <mutex>
#include <vector>

namespace ssne::combat_hud {

using Clock = std::chrono::steady_clock;
inline constexpr unsigned history_limit = 24;
inline constexpr auto feed_lifetime = std::chrono::seconds(5);
inline constexpr auto number_lifetime = std::chrono::milliseconds(1050);

enum class Weapon : uint8_t {
    Unknown, Chainsaw, Pistol, Uzi, Shotgun, Minigun, GrenadeLauncher, RocketLauncher,
    Flamethrower, Sniper, SirianGun, Cannon, SeriousBomb, DualPistols, HandGrenade
};

struct Event {
    uint64_t sequence = 0;
    unsigned player = 0, enemy = 0;
    std::array<float, 3> position{};
    float damage = 0;
    bool kill = false;
    Weapon weapon = Weapon::Unknown;
    Clock::time_point received{};
};

inline bool valid(const Event& event) {
    return event.player < 8 && event.enemy < 64 && event.weapon <= Weapon::HandGrenade &&
           std::isfinite(event.damage) && event.damage > 0.f && event.damage <= 1000000.f &&
           std::all_of(event.position.begin(), event.position.end(), [](float coordinate) {
               return std::isfinite(coordinate) && std::abs(coordinate) < 100000.f;
           });
}

class History {
    std::mutex mutex_;
    std::deque<Event> events_;
    uint64_t sequence_ = 0, epoch_ = 0;

    void append(Event event) {
        event.received = Clock::now();
        if (events_.size() == history_limit) events_.pop_front();
        events_.push_back(event);
    }

public:
    void record(Event event) {
        if (!valid(event)) return;
        std::scoped_lock lock(mutex_);
        event.sequence = ++sequence_;
        append(event);
    }

    void receive(uint64_t epoch, const std::vector<Event>& batch) {
        std::scoped_lock lock(mutex_);
        if (epoch != epoch_) {
            events_.clear();
            epoch_ = epoch;
            sequence_ = batch.empty() ? 0 : batch.back().sequence;
            return;
        }
        for (const auto& event : batch) {
            if (event.sequence <= sequence_) continue;
            sequence_ = event.sequence;
            append(event);
        }
    }

    std::vector<Event> recent() {
        std::scoped_lock lock(mutex_);
        const auto oldest = Clock::now() - feed_lifetime;
        while (!events_.empty() && events_.front().received < oldest) events_.pop_front();
        return {events_.begin(), events_.end()};
    }

    void clear() {
        std::scoped_lock lock(mutex_);
        events_.clear();
    }

    void reset() {
        std::scoped_lock lock(mutex_);
        events_.clear();
        sequence_ = epoch_ = 0;
    }
};

inline History authority, replica;
// Simulation thread only. Count confirmed enemy kills independently of the
// optional overlay, its display lifetime and its bounded event history.
inline std::array<uint64_t,8> enemy_kills{};

}
