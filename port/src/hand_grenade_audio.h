#pragma once

#include <SDL.h>
#include "gc/native_path.h"
#include <algorithm>
#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <limits>
#include <memory>
#include <vector>

namespace port {

class HandGrenadeAudio {
public:
    enum class Cue { Throw, Pickup };

    // Load once before opening the SDL audio device.
    void load(const std::filesystem::path& profile, const std::filesystem::path& packaged) {
        constexpr std::array names{"throw.wav", "pickup.wav"};
        for (size_t i = 0; i < clips_.size(); ++i) {
            const auto name = std::filesystem::path("ss2-hand-grenade") / names[i];
            clips_[i].samples = load_wav(profile / name);
            if (clips_[i].samples.empty() && !packaged.empty())
                clips_[i].samples = load_wav(packaged / name);
        }
    }

    bool has(Cue cue) const noexcept { return !clips_[static_cast<unsigned>(cue)].samples.empty(); }

    bool play(Cue cue) noexcept {
        auto& clip = clips_[static_cast<unsigned>(cue)];
        if (clip.samples.empty()) return false;
        clip.queued.fetch_add(1, std::memory_order_relaxed);
        return true;
    }

    // SDL callback thread only. Output is the existing 32 kHz S16 stereo mix.
    void mix(int16_t* output, uint32_t frames, int sfx_volume) noexcept {
        const size_t count = size_t(frames) * 2;
        const int volume = std::clamp(sfx_volume, 0, 100);
        for (auto& clip : clips_) {
            if (clip.samples.empty()) continue;
            const auto queued = clip.queued.load(std::memory_order_relaxed);
            const auto pending = std::min<uint64_t>(queued - clip.seen, clip.positions.size());
            clip.seen = queued;
            for (uint64_t i = 0; i < pending; ++i) {
                clip.positions[clip.next_voice] = 0;
                clip.next_voice = (clip.next_voice + 1) % clip.positions.size();
            }
            for (size_t& pos : clip.positions) {
                if (pos >= clip.samples.size()) continue;
                const auto length = std::min(count, clip.samples.size() - pos);
                for (size_t i = 0; i < length; ++i) {
                    const int value = int(output[i]) + int(clip.samples[pos + i]) * volume / 100;
                    output[i] = static_cast<int16_t>(std::clamp(value, -32768, 32767));
                }
                pos += length;
            }
        }
    }

private:
    struct Clip {
        static constexpr auto unused = std::numeric_limits<size_t>::max();
        std::vector<int16_t> samples;
        std::atomic<uint64_t> queued{0};
        std::array<size_t, 4> positions{unused, unused, unused, unused};
        uint64_t seen = 0;
        size_t next_voice = 0;
    };

    static std::vector<int16_t> load_wav(const std::filesystem::path& path) {
        std::error_code error;
        const auto file_size = std::filesystem::file_size(gc::native_path(path), error);
        if (error || file_size < 44 || file_size > 512 * 1024) return {};
        const auto utf8 = path.u8string();
        SDL_AudioSpec format{};
        Uint8* buffer = nullptr;
        Uint32 size = 0;
        if (!SDL_LoadWAV(reinterpret_cast<const char*>(utf8.c_str()), &format, &buffer, &size)) return {};
        std::unique_ptr<Uint8, decltype(&SDL_FreeWAV)> wav(buffer, SDL_FreeWAV);
        if (format.freq != 44100 || format.channels != 1 || format.format != AUDIO_S16LSB ||
            !size || size > 512 * 1024 || size % sizeof(int16_t)) return {};
        SDL_AudioCVT convert{};
        if (SDL_BuildAudioCVT(&convert, format.format, format.channels, format.freq,
                             AUDIO_S16SYS, 2, 32000) < 0 ||
            convert.len_mult <= 0 || convert.len_mult > 64) return {};
        std::vector<int16_t> samples(size_t(size) * convert.len_mult / sizeof(int16_t));
        convert.buf = reinterpret_cast<Uint8*>(samples.data());
        convert.len = static_cast<int>(size);
        std::copy_n(wav.get(), size, convert.buf);
        if (SDL_ConvertAudio(&convert) < 0 || convert.len_cvt <= 0 || convert.len_cvt % 4) return {};
        samples.resize(size_t(convert.len_cvt) / sizeof(int16_t));
        return samples;
    }

    std::array<Clip, 2> clips_;
};

} // namespace port
