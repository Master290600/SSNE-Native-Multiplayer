#pragma once

#include <cstdint>
#include <filesystem>
#include <functional>
#include <span>
#include <string_view>
#include <vulkan/vulkan_core.h>
#include "ssne/wide_angle_projection.h"
#include <memory>
#include <string>
#include <vector>

namespace ssne::gx {
struct GpuFrame;
struct Texture;
namespace hd { struct TextureSettings; }

namespace vulkan {

struct Device {
    VkInstance instance{};
    VkPhysicalDevice physical{};
    VkDevice device{};
    VkQueue queue{};
    uint32_t family{};
    VkSurfaceKHR surface{};
};

struct TextureView {
    VkSampler sampler{};
    VkImageView view{};
    VkImageLayout layout{};
    uint32_t width{}, height{};
    uint64_t generation{};
    explicit operator bool() const { return view != VK_NULL_HANDLE; }
};

// Native GX execution. The caller owns the frame and uses the resulting Vulkan
// image for presentation. The surface must outlive the swap chain.
class Replay {
public:
    explicit Replay(bool validation);
    Replay(bool validation, void* window, const std::filesystem::path& shader_compiler,
           const std::filesystem::path& shader_cache);

    ~Replay();
    Replay(const Replay&) = delete;
    Replay& operator=(const Replay&) = delete;

    const std::string& gpu_name() const;
    void execute(const GpuFrame& frame, const std::filesystem::path& shader_directory = {});
    void submit(const GpuFrame& frame);
    void set_hd_textures(const hd::TextureSettings& settings,
                         bool (*paint_prompts)(const Texture&, int, int, std::vector<uint32_t>&));
    Device device() const;
    PFN_vkVoidFunction proc(const char* name) const;
    TextureView display_view();
    WideAngleProjection display_projection() const;
    TextureView create_texture(uint32_t width, uint32_t height, const void* rgba);
    void destroy_texture(TextureView view);
    void set_scale(int scale, int native_height = 0, bool supersample = false);
    int scale() const;
    void set_anisotropy(int level);
    int anisotropy() const;
    void set_antialiasing(unsigned samples, bool fxaa);
    unsigned msaa() const;
    void set_player_views(bool enabled, float fov);

    std::vector<uint32_t> read_display(int& width, int& height);
    std::vector<uint32_t> read_copy(uint64_t id, int& width, int& height);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace vulkan
} // namespace ssne::gx

