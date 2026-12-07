#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <deque>
#include <optional>

namespace port::coop {

struct NativeCutsceneKey {
    uint64_t epoch = 0, vote = 0;
    uint32_t reference = 0;
    bool operator==(const NativeCutsceneKey&) const = default;
};

// Camera-only playout. Network snapshots still own all cue, vote and scene
// boundaries. This buffer never predicts a new camera pose.
class NativeCutscenePresentation {
public:
    using Camera = std::array<float, 14>;
    struct View { Camera camera; bool interpolated = false; };
    bool ready(NativeCutsceneKey key) const { return key_ == key && !samples_.empty(); }
    static bool valid(const Camera& camera) {
        return std::all_of(camera.begin(), camera.end(), [](float value) {
            return std::isfinite(value) && std::abs(value) <= 1000000.f;
        }) && camera[12] > 0 && camera[12] < 180 && camera[13] >= 0 && camera[13] <= 1024;
    }

    void reset() {
        samples_.clear();
        key_ = {};
        cursor_ = last_render_ = variation_ = 0;
        interval_ = 1. / 60;
    }

    void push(NativeCutsceneKey key, double host, double received, const Camera& camera) {
        if (!key.epoch || !key.vote || !key.reference || !std::isfinite(host) ||
            !std::isfinite(received) || !valid(camera)) return;
        if (key_ != key) {
            reset();
            key_ = key;
        }
        bool continuous = false;
        if (samples_.empty()) {
            cursor_ = host;
            last_render_ = received;
        } else {
            const auto& previous = samples_.back();
            const auto span = host - previous.host;
            // Votes and other metadata can revise the same capture. A repeated
            // timestamp does not represent camera motion or arrival jitter.
            if (span <= 0 || received < previous.received) return;
            interval_ = .8 * interval_ + .2 * std::clamp(span, .008, .10);
            const auto jitter = std::abs((received - previous.received) - span);
            variation_ = std::max(variation_ * std::exp(-span / 3.), std::clamp(jitter, 0., .12));
            continuous = continuous_motion(previous.camera, camera, span);
        }
        samples_.push_back({host, received, camera, continuous});
        if (samples_.size() > 32) samples_.pop_front();
    }

    std::optional<View> sample(NativeCutsceneKey key, double now) {
        if (key_ != key || samples_.empty() || !std::isfinite(now)) return std::nullopt;
        const auto& latest = samples_.back();
        const auto target = latest.host + std::clamp(now - latest.received, 0., .25) - delay();
        const auto dt = std::clamp(now - last_render_, 0., .10);
        last_render_ = std::max(last_render_, now);
        // A burst can increase the requested delay. Slow the camera rather
        // than replaying motion already shown to the player.
        const auto next = target - cursor_ > .25 ? target :
            cursor_ + dt * std::clamp(1. + (target - cursor_) * 4., .9, 1.1);
        cursor_ = std::clamp(std::max(cursor_, next), samples_.front().host, latest.host);
        while (samples_.size() > 1 && samples_[1].host <= cursor_) samples_.pop_front();
        const auto& before = samples_.front();
        if (samples_.size() < 2 || cursor_ <= before.host || !samples_[1].continuous)
            return View{before.camera};
        const auto& after = samples_[1];
        const auto alpha = static_cast<float>((cursor_ - before.host) / (after.host - before.host));
        return View{blend(before.camera, after.camera, alpha), true};
    }

    double delay() const { return std::clamp(interval_ + .008 + variation_, .025, .15); }

private:
    using Direction = std::array<float, 3>;
    struct Sample { double host, received; Camera camera; bool continuous; };
    std::deque<Sample> samples_;
    NativeCutsceneKey key_{};
    double cursor_ = 0, last_render_ = 0, interval_ = 1. / 60, variation_ = 0;

    static Direction row(const Camera& camera, unsigned offset) {
        return {camera[offset], camera[offset + 1], camera[offset + 2]};
    }
    static float dot(const Direction& a, const Direction& b) {
        return a[0]*b[0] + a[1]*b[1] + a[2]*b[2];
    }
    static Direction cross(const Direction& a, const Direction& b) {
        return {a[1]*b[2] - a[2]*b[1], a[2]*b[0] - a[0]*b[2], a[0]*b[1] - a[1]*b[0]};
    }
    static Direction normalized(Direction a) {
        const auto norm = std::sqrt(dot(a, a));
        for (auto& v : a) v /= norm;
        return a;
    }

    static bool continuous_motion(const Camera& a, const Camera& b, double span) {
        if (span > .25 || std::abs(a[12] - b[12]) > 12.f) return false;
        double distance2 = 0;
        for (const unsigned index : {3u, 7u, 11u}) {
            const double displacement = b[index] - a[index];
            distance2 += displacement * displacement;
        }
        const auto limit = std::max(6., 140. * span);
        if (distance2 > limit * limit) return false;
        const auto ax = row(a, 0), ay = row(a, 4), az = row(a, 8);
        const auto bx = row(b, 0), by = row(b, 4), bz = row(b, 8);
        // Avoid blending a hard pan, reflected/degenerate data, or unusual
        // non-rigid matrices. Such samples are still displayed verbatim.
        const auto rigid = [](const Direction& x, const Direction& y, const Direction& z) {
            return std::abs(dot(x, x) - 1) < .12f && std::abs(dot(y, y) - 1) < .12f &&
                   std::abs(dot(z, z) - 1) < .12f && std::abs(dot(x, y)) < .12f &&
                   std::abs(dot(x, z)) < .12f && std::abs(dot(y, z)) < .12f &&
                   dot(cross(x, y), z) > .8f;
        };
        return rigid(ax, ay, az) && rigid(bx, by, bz) &&
               dot(ax, bx) > .65f && dot(ay, by) > .65f && dot(az, bz) > .65f;
    }

    static Camera blend(const Camera& a, const Camera& b, float t) {
        if (a == b) return a;
        if (t <= 0) return a;
        if (t >= 1) return b;
        Camera camera;
        for (unsigned i = 0; i < camera.size(); ++i) camera[i] = std::lerp(a[i], b[i], t);
        // The native camera consumes a rigid affine basis. Blending its three
        // basis vectors independently would temporarily skew the view.
        const auto x = normalized(row(camera, 0));
        auto y = row(camera, 4);
        const auto projection = dot(x, y);
        for (unsigned i = 0; i < 3; ++i) y[i] -= projection * x[i];
        y = normalized(y);
        const auto z = cross(x, y);
        for (unsigned i = 0; i < 3; ++i) {
            camera[i] = x[i];
            camera[4 + i] = y[i];
            camera[8 + i] = z[i];
        }
        return camera;
    }
};

} // namespace port::coop
