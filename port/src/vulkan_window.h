#pragma once

#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

struct SDL_Window;
struct ImDrawData;

namespace port {

struct VulkanGameImage {
    uint64_t texture = 0, sequence = 0;
    int width = 0, height = 0;
    float wide = 1.f;
    int scale = 0;
};

#ifdef SSNE_NATIVE_VULKAN
class VulkanWindow {
public:
    VulkanWindow(SDL_Window* window, const std::filesystem::path& shader_compiler,
                 const std::filesystem::path& shader_cache, bool validation, bool vsync);
    ~VulkanWindow();
    VulkanWindow(const VulkanWindow&) = delete;
    VulkanWindow& operator=(const VulkanWindow&) = delete;

    const std::string& gpu_name() const;
    bool run_gx(bool player_views, float fov);
    void set_scale(int scale, int native_height = 0, bool supersample = false);
    void set_anisotropy(int level);
    int anisotropy() const;
    void set_antialiasing(unsigned samples, bool fxaa);
    unsigned msaa() const;
    VulkanGameImage game_image() const;
    std::vector<uint32_t> read_game(int& width, int& height);
    uint64_t upload_texture(int width, int height, const void* rgba);
    void release_texture(uint64_t texture);
    void new_frame();
    void rebuild_fonts();
    void present(SDL_Window* window, ImDrawData* draw, bool vsync, bool capture);
    const std::vector<uint32_t>& captured_pixels(int& width, int& height) const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

#else
class VulkanWindow {
public:
    const std::string& gpu_name() const { static const std::string name; return name; }
    bool run_gx(bool,float) { return false; }
    void set_scale(int, int = 0, bool = false) {}
    void set_anisotropy(int) {}
    int anisotropy() const { return 1; }
    void set_antialiasing(unsigned, bool) {}
    unsigned msaa() const { return 1; }
    VulkanGameImage game_image() const { return {}; }
    std::vector<uint32_t> read_game(int&,int&) { return {}; }
    uint64_t upload_texture(int,int,const void*) { return 0; }
    void release_texture(uint64_t) {}
    void new_frame() {}
    void rebuild_fonts() {}
    void present(SDL_Window*,ImDrawData*,bool,bool) {}
    const std::vector<uint32_t>& captured_pixels(int&,int&) const { static const std::vector<uint32_t> none; return none; }
};
#endif

} // namespace port

