#pragma once

#include "hd_texture_runtime.h"
#include "gx_hd_sky.h"

#include <condition_variable>
#include <deque>
#include <mutex>
#include <optional>
#include <thread>
#include <utility>

namespace ssne::gx::vulkan {

using HdKey = std::pair<std::string, uint64_t>;
using HdKeyView = std::pair<std::string_view, uint64_t>;
struct HdKeyLess {
    using is_transparent = void;
    bool operator()(HdKeyView a, HdKeyView b) const { return a < b; }
};
using PromptPainter = bool (*)(const Texture&, int, int, std::vector<uint32_t>&);

class HdStream {
public:
    struct Request {
        HdKey key;
        std::filesystem::path path;
        hd::Pack::Dimensions original;
        int scale = 0;
        std::shared_ptr<const Texture> source;
        PromptPainter paint_prompts = nullptr;
    };

    struct Result {
        HdKey key;
        hd::Pack::Dimensions original;
        hd::Image image;
        bool signed_sky = false;
    };

    ~HdStream() {
        {
            std::lock_guard lock(mutex_);
            stop_ = true;
        }
        changed_.notify_one();
        if (worker_.joinable()) worker_.join();
    }

    void reset() {
        {
            std::lock_guard lock(mutex_);
            ++generation_;
            waiting_.clear();
            ready_.clear();
            ready_bytes_ = 0;
        }
        changed_.notify_one();
    }

    void enqueue(Request request) {
        {
            std::lock_guard lock(mutex_);
            if (!worker_.joinable()) worker_ = std::thread([this] { decode(); });
            waiting_.push_back(std::move(request));
        }
        changed_.notify_one();
    }

    std::optional<Result> take(size_t byte_budget, bool allow_large_first) {
        std::unique_lock lock(mutex_);
        if (ready_.empty()) return {};
        const auto bytes = ready_.front().image.rgba.size() * sizeof(uint32_t);
        if (!allow_large_first && bytes > byte_budget) return {};
        auto result = std::move(ready_.front());
        ready_.pop_front();
        ready_bytes_ -= bytes;
        lock.unlock();
        changed_.notify_one();
        return result;
    }

private:
    void decode() {
        constexpr size_t budget = 96u * 1024 * 1024;
        for (;;) {
            std::unique_lock lock(mutex_);
            changed_.wait(lock, [&] { return stop_ || (!waiting_.empty() && ready_bytes_ < budget); });
            if (stop_) return;
            auto request = std::move(waiting_.front());
            waiting_.pop_front();
            const auto generation = generation_;
            lock.unlock();

            Result result{std::move(request.key), request.original, {}};
            if (hd::load(request.path, request.original.w, request.original.h, result.image)) {
                auto& image = result.image;
                const bool repair = request.source && hd::elephant_atlas_needs_repair(result.key.first, image);
                hd::limit_upload_scale(image, request.original.w, request.original.h, request.scale);
                if (result.key.first == hd::hud_crosshair_key) hd::clear_pal_uzi_gutter(image.rgba, image.w);
                if (repair) hd::repair_elephant_pixels(*request.source, image);
                result.signed_sky = hd_sky::a114_asset_matches(hd_sky::a114_dependency(result.key.first), image);
                if (request.paint_prompts && request.source &&
                    !request.paint_prompts(*request.source, image.w, image.h, image.rgba))
                    image = {};
            }

            lock.lock();
            if (generation == generation_) {
                ready_bytes_ += result.image.rgba.size() * sizeof(uint32_t);
                ready_.push_back(std::move(result));
            }
        }
    }

    std::mutex mutex_;
    std::condition_variable changed_;
    std::thread worker_;
    std::deque<Request> waiting_;
    std::deque<Result> ready_;
    size_t ready_bytes_ = 0;
    uint64_t generation_ = 0;
    bool stop_ = false;
};

} // namespace ssne::gx::vulkan
