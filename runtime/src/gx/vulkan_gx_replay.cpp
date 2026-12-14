#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#define VK_NO_PROTOTYPES
#define VK_USE_PLATFORM_WIN32_KHR
#include <vulkan/vulkan.h>

#include "vulkan_gx_replay.h"
#include "gx_gpu_frame.h"
#include "ssne/native_survival.h"
#include "vulkan_gx_shaders.h"
#include "vulkan_hd_stream.h"
#include "gx_view_overlay.h"
#include "gc/sha256.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <mutex>
#include <sstream>
#include <iomanip>
#include <bit>
#include <cstring>
#include <cmath>
#include <fstream>
#include <tuple>
#include <map>
#include <set>
#include <stdexcept>
#include <utility>
#include <unordered_map>

namespace ssne::gx::vulkan {
namespace {

void check(VkResult result, const char* operation) {
    if (result != VK_SUCCESS)
        throw std::runtime_error(std::string(operation) + " (VkResult " + std::to_string(result) + ")");
}

template <typename Function, typename Get>
void bind(Function& function, Get&& get, const char* name) {
    function = reinterpret_cast<Function>(get(name));
    if (!function) throw std::runtime_error(std::string("Vulkan entry point missing: ") + name);
}

constexpr VkFormat kColor = VK_FORMAT_R8G8B8A8_UNORM;
constexpr VkFormat kDepth = VK_FORMAT_D32_SFLOAT;

struct Image {
    VkImage handle = {};
    VkImageView view = {};
    VkDeviceMemory memory = {};
    VkImageAspectFlags aspect = {};
    VkExtent2D extent = {};
    VkImageLayout layout = VK_IMAGE_LAYOUT_UNDEFINED;
    uint32_t levels = 1;
};

struct Buffer {
    VkBuffer handle = {};
    VkDeviceMemory memory = {};
    char* mapped = nullptr;
};

struct UploadBuffer {
    Buffer buffer;
    VkDeviceSize capacity = 0, used = 0;
};

struct TextureBinding {
    VkSampler sampler{};
    VkImageView view{};
    bool operator==(const TextureBinding&) const = default;
};

using DrawTextures = std::array<TextureBinding, 8>;

struct DrawTexturesHash {
    size_t operator()(const DrawTextures& textures) const noexcept {
        size_t hash = 0;
        const auto append = [&](size_t value) { hash ^= value + 0x9e3779b9u + (hash << 6) + (hash >> 2); };
        for (const auto& texture : textures) {
            append(std::hash<VkSampler>{}(texture.sampler));
            append(std::hash<VkImageView>{}(texture.view));
        }
        return hash;
    }
};

constexpr VkImageUsageFlags kTransfer = VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;

} // namespace

struct Replay::Impl {
    HMODULE loader = {};
    VkInstance instance = {};
    VkPhysicalDevice physical = {};
    VkDevice device = {};
    VkQueue queue = {};
    VkCommandPool pool = {};
    VkCommandBuffer commands = {};
    VkFence fence = {};
    bool recording = false, drawing_efb = false, batching_frame = false, in_flight = false;
    std::vector<UploadBuffer> staging_buffers;
    std::vector<Image> retired_images;
    VkDeviceSize uniform_alignment = 1;
    VkDeviceSize upload_alignment = 4;
    VkPhysicalDeviceMemoryProperties memory = {};
    std::string name;
    VkSurfaceKHR surface{};
    uint32_t queue_family{};
    PFN_vkGetInstanceProcAddr get_instance = nullptr;
    PFN_vkGetDeviceProcAddr get_device = nullptr;
    std::filesystem::path compiler, shader_cache;
    std::unordered_map<std::string, std::vector<uint32_t>> shader_library;
    VkPipelineCache pipeline_cache = {};
    bool pipeline_cache_changed = false;
    uint64_t render_frame = 0, display_generation = 0;
    int scale = 1, applied_scale = 1, display_scale = 1;
    int native_height = 0, applied_native_height = 0;
    bool supersample = false;
    int anisotropy = 1, max_anisotropy = 1;
    bool player_views = false;
    float fov = 63.f;
    Image efb, depth, resolved_color, resolved_depth, display, fxaa_display, warp_color, warp_depth;
    VkSampleCountFlags supported_samples = VK_SAMPLE_COUNT_1_BIT;
    VkSampleCountFlagBits samples = VK_SAMPLE_COUNT_1_BIT, applied_samples = VK_SAMPLE_COUNT_1_BIT;
    bool fxaa = false, presented_fxaa = false;
    bool multisampled() const { return applied_samples != VK_SAMPLE_COUNT_1_BIT; }
    Image& presentation_image() { return presented_fxaa ? fxaa_display : display; }
    WideAngleProjection displayed_projection;
    float wide = 1.f;
    double raster_scale() const { return applied_native_height ? double(applied_native_height) / 448. : applied_scale; }
    int sx(int x) const { return int(std::lround(double(x) * wide * raster_scale())); }
    int sy(int y) const { return int(std::lround(y * raster_scale())); }
    struct Resident {
        Image image;
        uint64_t used = 0;
        uint32_t dst_tag = 0;
    };
    std::map<uint64_t, Resident> copies;
    std::map<std::tuple<uint64_t, uint8_t, bool>, Resident> converted;
    std::map<uint64_t, Resident> uploaded;
    struct HdResident { Image image; uint64_t used = 0; size_t bytes = 0; unsigned extra_levels = 0; bool traced = false, signed_sky = false; };
    struct HdMatch { std::string key; uint64_t used = 0; };
    hd::TextureSettings hd_settings;
    hd::Pack hd_pack;
    hd::Levels hd_levels;
    HdStream hd_stream;
    PromptPainter paint_prompts = nullptr;
    std::array<std::string, 3> hd_rocket_keys;
    std::unordered_map<uint64_t, HdMatch> hd_matches;
    std::map<HdKey, HdResident, HdKeyLess> hd_images;
    std::set<HdKey, HdKeyLess> hd_pending, hd_rejected;
    size_t hd_bytes = 0;
    bool a94_sky_active = false, a114_sky_configured = false;
    unsigned a94_observed = 0, a114_observed = 0;
    std::array<Image*, std::size(hd_sky::a114_sky_faces)> a114_sky_images{};
    std::array<std::vector<Image>, 2> available_copies;
    VkDeviceSize pooled_copy_bytes = 0;
    std::map<VkImageView, Image> ui_textures;
    std::map<std::pair<std::string, std::string>, unsigned> shader_ids;
    std::unordered_map<std::string, unsigned> shader_keys;
    std::string shader_key;
    std::map<std::tuple<unsigned, bool, unsigned, unsigned, unsigned, int>, VkSampler> samplers;
    std::map<std::tuple<unsigned, uint32_t, uint32_t, uint32_t, bool, bool, bool, bool, bool, VkSampleCountFlagBits>, VkPipeline> pipelines;
    std::vector<std::pair<VkShaderModule, VkShaderModule>> shader_modules;
    VkDescriptorSetLayout draw_layout = {};
    VkPipelineLayout pipeline_layout = {};
    VkDescriptorSetLayout copy_layout = {};
    VkPipelineLayout copy_pipeline_layout = {};
    VkShaderModule copy_vs = {}, copy_fs = {}, warp_fs = {}, fxaa_fs = {};
    std::map<std::pair<unsigned, VkSampleCountFlagBits>, VkPipeline> copy_pipelines;
    std::vector<VkDescriptorPool> descriptor_pools;
    // Sets are immutable during a submission and share the same uniform buffers.
    std::unordered_map<DrawTextures, VkDescriptorSet, DrawTexturesHash> draw_sets;
    VkPipeline bound_draw_pipeline{};
    VkSampler white_sampler{};
    VkRect2D draw_scissor{};
    bool draw_scissor_valid = false;
    size_t descriptor_pool_index = 0;
    unsigned descriptors_used = 0;
    Buffer vertex_buffer, index_buffer, vertex_uniform_buffer, fragment_uniform_buffer;
    VkDeviceSize vertex_capacity = 0, index_capacity = 0;
    VkDeviceSize uniform_capacity = 0, vertex_stride = 0, fragment_stride = 0;
    size_t uniform_index = 0;
    Image white;
    uint64_t recorded_draws = 0, descriptor_writes = 0, upload_copies = 0, upload_allocations = 0;
    uint64_t color_resolve_pixels = 0, depth_resolve_pixels = 0;

#define SSNE_VK_INSTANCE_FUNCTIONS(F) \
    F(DestroyInstance) F(EnumeratePhysicalDevices) F(GetPhysicalDeviceProperties) \
    F(GetPhysicalDeviceFeatures2) F(GetPhysicalDeviceProperties2) F(GetPhysicalDeviceImageFormatProperties) \
    F(GetPhysicalDeviceQueueFamilyProperties) \
    F(GetPhysicalDeviceMemoryProperties) F(GetPhysicalDeviceFormatProperties) F(CreateDevice)
#define SSNE_VK_DEVICE_FUNCTIONS(F) \
    F(DestroyDevice) F(GetDeviceQueue) F(CreateCommandPool) F(DestroyCommandPool) \
    F(AllocateCommandBuffers) F(ResetCommandPool) F(BeginCommandBuffer) F(EndCommandBuffer) \
    F(CreateFence) F(DestroyFence) F(WaitForFences) F(ResetFences) F(QueueSubmit) F(DeviceWaitIdle) \
    F(CreateImage) F(DestroyImage) F(GetImageMemoryRequirements) F(BindImageMemory) \
    F(CreateImageView) F(DestroyImageView) F(AllocateMemory) F(FreeMemory) \
    F(CreateBuffer) F(DestroyBuffer) F(GetBufferMemoryRequirements) F(BindBufferMemory) F(MapMemory) F(UnmapMemory) \
    F(CmdPipelineBarrier) F(CmdBeginRendering) F(CmdEndRendering) F(CmdClearAttachments) \
    F(CmdClearColorImage) F(CmdClearDepthStencilImage) F(CmdBlitImage) F(CmdCopyImageToBuffer) \
    F(CmdCopyBufferToImage) F(CreateSampler) F(DestroySampler) F(CreateShaderModule) F(DestroyShaderModule) \
    F(CreatePipelineCache) F(DestroyPipelineCache) F(GetPipelineCacheData) \
    F(CreatePipelineLayout) F(DestroyPipelineLayout) F(CreateGraphicsPipelines) F(DestroyPipeline) \
    F(CreateDescriptorSetLayout) F(DestroyDescriptorSetLayout) F(CreateDescriptorPool) F(DestroyDescriptorPool) \
    F(ResetDescriptorPool) F(AllocateDescriptorSets) F(UpdateDescriptorSets) F(CmdSetViewport) F(CmdSetScissor) \
    F(CmdBindPipeline) F(CmdBindDescriptorSets) F(CmdBindVertexBuffers) F(CmdBindIndexBuffer) \
    F(CmdDrawIndexed) F(CmdDraw) F(CmdPushConstants) F(CmdCopyImage) F(CmdResolveImage)
#define SSNE_VK_DECLARE(fn) PFN_vk##fn fn = nullptr;
    SSNE_VK_INSTANCE_FUNCTIONS(SSNE_VK_DECLARE)
    SSNE_VK_DECLARE(CreateWin32SurfaceKHR)
    SSNE_VK_DECLARE(DestroySurfaceKHR)
    SSNE_VK_DECLARE(GetPhysicalDeviceSurfaceSupportKHR)
    SSNE_VK_DEVICE_FUNCTIONS(SSNE_VK_DECLARE)
#undef SSNE_VK_DECLARE

    ~Impl() {
        if (device && DeviceWaitIdle) DeviceWaitIdle(device);
        if (pipeline_cache) {
            save_pipeline_cache();
            DestroyPipelineCache(device, pipeline_cache, nullptr);
        }
        for (auto& staging : staging_buffers) destroy(staging.buffer);
        for (auto& image : retired_images) destroy(image);
        if (std::getenv("SSNE_VULKAN_GX_STATS"))
            std::fprintf(stderr, "[vulkan-gx] draws=%llu draw_descriptor_writes=%llu uploads=%llu upload_allocations=%llu "
                                 "color_resolve_pixels=%llu depth_resolve_pixels=%llu\n",
                         (unsigned long long)recorded_draws, (unsigned long long)descriptor_writes,
                         (unsigned long long)upload_copies, (unsigned long long)upload_allocations,
                         (unsigned long long)color_resolve_pixels, (unsigned long long)depth_resolve_pixels);
        destroy_draw_resources();
        for (auto& [id, item] : copies) destroy(item.image);
        for (auto& [key, item] : hd_images) destroy(item.image);
        for (auto& pool : available_copies)
            for (auto& image : pool) destroy(image);
        for (auto& [id, image] : ui_textures) destroy(image);
        destroy(warp_depth);
        destroy(warp_color);
        destroy(display);
        destroy(fxaa_display);
        destroy(resolved_color);
        destroy(resolved_depth);
        destroy(depth);
        destroy(efb);
        if (fence) DestroyFence(device, fence, nullptr);
        if (pool) DestroyCommandPool(device, pool, nullptr);
        if (device && DestroyDevice) DestroyDevice(device, nullptr);
        if (surface && DestroySurfaceKHR) DestroySurfaceKHR(instance, surface, nullptr);
        if (instance && DestroyInstance) DestroyInstance(instance, nullptr);
        if (loader) FreeLibrary(loader);
    }

    void open(bool validation, HWND window = nullptr) {
        loader = LoadLibraryExW(L"vulkan-1.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        if (!loader) throw std::runtime_error("The Windows Vulkan loader is unavailable");
        get_instance = std::bit_cast<PFN_vkGetInstanceProcAddr>(GetProcAddress(loader, "vkGetInstanceProcAddr"));
        if (!get_instance) throw std::runtime_error("The Windows Vulkan loader has no vkGetInstanceProcAddr");
        const auto create = reinterpret_cast<PFN_vkCreateInstance>(get_instance(nullptr, "vkCreateInstance"));
        if (!create) throw std::runtime_error("The Windows Vulkan loader cannot create an instance");

        const VkApplicationInfo application{VK_STRUCTURE_TYPE_APPLICATION_INFO, nullptr, "SSNE GX", 1,
                                             "SSNE", 1, VK_API_VERSION_1_3};
        const char* layer = "VK_LAYER_KHRONOS_validation";
        VkInstanceCreateInfo info{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
        info.pApplicationInfo = &application;
        info.enabledLayerCount = validation ? 1u : 0u;
        info.ppEnabledLayerNames = validation ? &layer : nullptr;
        constexpr const char* surface_extensions[] = {VK_KHR_SURFACE_EXTENSION_NAME,
                                                       VK_KHR_WIN32_SURFACE_EXTENSION_NAME};
        if (window) {
            info.enabledExtensionCount = uint32_t(std::size(surface_extensions));
            info.ppEnabledExtensionNames = surface_extensions;
        }
        const auto result = create(&info, nullptr, &instance);
        if (validation && result == VK_ERROR_LAYER_NOT_PRESENT)
            throw std::runtime_error("VK_LAYER_KHRONOS_validation is unavailable");
        check(result, "vkCreateInstance");

        const auto get = [&](const char* entry) { return get_instance(instance, entry); };
#define SSNE_VK_LOAD(fn) bind(fn, get, "vk" #fn);
        SSNE_VK_INSTANCE_FUNCTIONS(SSNE_VK_LOAD)
        if (window) {
            SSNE_VK_LOAD(CreateWin32SurfaceKHR)
            SSNE_VK_LOAD(DestroySurfaceKHR)
            SSNE_VK_LOAD(GetPhysicalDeviceSurfaceSupportKHR)
            const VkWin32SurfaceCreateInfoKHR surface_info{VK_STRUCTURE_TYPE_WIN32_SURFACE_CREATE_INFO_KHR,
                                                           nullptr, 0, GetModuleHandleW(nullptr), window};
            check(CreateWin32SurfaceKHR(instance, &surface_info, nullptr, &surface), "vkCreateWin32SurfaceKHR");
        }
#undef SSNE_VK_LOAD
        bind(get_device, get, "vkGetDeviceProcAddr");
        uint32_t count = 0;
        check(EnumeratePhysicalDevices(instance, &count, nullptr), "vkEnumeratePhysicalDevices");
        std::vector<VkPhysicalDevice> adapters(count);
        check(EnumeratePhysicalDevices(instance, &count, adapters.data()), "vkEnumeratePhysicalDevices");
        uint32_t family = 0;
        bool discrete = false;
        for (const auto candidate : adapters) {
            VkPhysicalDeviceProperties properties{};
            GetPhysicalDeviceProperties(candidate, &properties);
            if (properties.apiVersion < VK_API_VERSION_1_3 || properties.deviceType == VK_PHYSICAL_DEVICE_TYPE_CPU)
                continue;
            VkPhysicalDeviceVulkan13Features dynamic{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES};
            VkPhysicalDeviceFeatures2 features{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, &dynamic};
            GetPhysicalDeviceFeatures2(candidate, &features);
            VkFormatProperties color{}, depth_format{};
            GetPhysicalDeviceFormatProperties(candidate, kColor, &color);
            GetPhysicalDeviceFormatProperties(candidate, kDepth, &depth_format);
            constexpr VkFormatFeatureFlags needed = VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT |
                VK_FORMAT_FEATURE_BLIT_SRC_BIT | VK_FORMAT_FEATURE_BLIT_DST_BIT |
                VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT;
            if (!dynamic.dynamicRendering || !dynamic.shaderDemoteToHelperInvocation || !features.features.shaderClipDistance || !features.features.dualSrcBlend ||
                !features.features.depthClamp || !features.features.logicOp || (color.optimalTilingFeatures & needed) != needed ||
                (depth_format.optimalTilingFeatures & (VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT |
                    VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT)) != (VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT |
                    VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT))
                continue;
            uint32_t family_count = 0;
            GetPhysicalDeviceQueueFamilyProperties(candidate, &family_count, nullptr);
            std::vector<VkQueueFamilyProperties> families(family_count);
            GetPhysicalDeviceQueueFamilyProperties(candidate, &family_count, families.data());
            for (uint32_t i = 0; i < family_count; ++i) {
                if (!families[i].queueCount || !(families[i].queueFlags & VK_QUEUE_GRAPHICS_BIT)) continue;
                if (surface) {
                    VkBool32 presents = VK_FALSE;
                    if (GetPhysicalDeviceSurfaceSupportKHR(candidate, i, surface, &presents) != VK_SUCCESS || !presents)
                        continue;
                }
                if (!physical || (!discrete && properties.deviceType == VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU)) {
                    family = i;
                    physical = candidate;
                    name = properties.deviceName;
                    discrete = properties.deviceType == VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU;
                }
                break;
            }
        }
        if (!physical) throw std::runtime_error("No Vulkan 1.3 GPU with dynamic rendering and the GX formats");
        VkPhysicalDeviceProperties properties{};
        constexpr auto color_usage = kTransfer | VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
        constexpr auto depth_usage = kTransfer | VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT;
        VkPhysicalDeviceDepthStencilResolveProperties resolve{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DEPTH_STENCIL_RESOLVE_PROPERTIES};
        VkPhysicalDeviceProperties2 extended{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2, &resolve};
        GetPhysicalDeviceProperties2(physical, &extended);
        properties = extended.properties;
        VkImageFormatProperties color_image{}, depth_image{};
        if ((resolve.supportedDepthResolveModes & VK_RESOLVE_MODE_SAMPLE_ZERO_BIT) &&
            GetPhysicalDeviceImageFormatProperties(physical, kColor, VK_IMAGE_TYPE_2D, VK_IMAGE_TILING_OPTIMAL,
                                                  color_usage, 0, &color_image) == VK_SUCCESS &&
            GetPhysicalDeviceImageFormatProperties(physical, kDepth, VK_IMAGE_TYPE_2D, VK_IMAGE_TILING_OPTIMAL,
                                                  depth_usage, 0, &depth_image) == VK_SUCCESS) {
            supported_samples = properties.limits.framebufferColorSampleCounts & properties.limits.framebufferDepthSampleCounts &
                                color_image.sampleCounts & depth_image.sampleCounts;
        }
        uniform_alignment = properties.limits.minUniformBufferOffsetAlignment;
        upload_alignment = std::max<VkDeviceSize>(4, properties.limits.optimalBufferCopyOffsetAlignment);
        VkPhysicalDeviceFeatures2 features{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2};
        GetPhysicalDeviceFeatures2(physical, &features);
        if (features.features.samplerAnisotropy)
            max_anisotropy = std::clamp(int(properties.limits.maxSamplerAnisotropy), 1, 16);

        const float priority = 1.f;
        const VkDeviceQueueCreateInfo queue_info{VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, nullptr, 0,
                                                family, 1, &priority};
        VkPhysicalDeviceVulkan13Features dynamic{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES};
        dynamic.dynamicRendering = dynamic.shaderDemoteToHelperInvocation = VK_TRUE;
        VkDeviceCreateInfo device_info{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO};
        device_info.pNext = &dynamic;
        VkPhysicalDeviceFeatures enabled{};
        enabled.shaderClipDistance = enabled.dualSrcBlend = enabled.depthClamp = enabled.logicOp = VK_TRUE;
        enabled.samplerAnisotropy = max_anisotropy > 1;
        device_info.pEnabledFeatures = &enabled;
        device_info.queueCreateInfoCount = 1;
        device_info.pQueueCreateInfos = &queue_info;
        constexpr const char* swapchain_extension = VK_KHR_SWAPCHAIN_EXTENSION_NAME;
        if (surface) {
            device_info.enabledExtensionCount = 1;
            device_info.ppEnabledExtensionNames = &swapchain_extension;
        }
        check(CreateDevice(physical, &device_info, nullptr, &device), "vkCreateDevice");
        queue_family = family;
        const auto device_proc = [&](const char* entry) { return get_device(device, entry); };
#define SSNE_VK_LOAD(fn) bind(fn, device_proc, "vk" #fn);
        SSNE_VK_DEVICE_FUNCTIONS(SSNE_VK_LOAD)
#undef SSNE_VK_LOAD
        GetPhysicalDeviceMemoryProperties(physical, &memory);
        GetDeviceQueue(device, family, 0, &queue);
        if (!shader_cache.empty()) open_pipeline_cache(properties);
        const VkCommandPoolCreateInfo pool_info{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO, nullptr,
                                                 VK_COMMAND_POOL_CREATE_TRANSIENT_BIT, family};
        check(CreateCommandPool(device, &pool_info, nullptr, &pool), "vkCreateCommandPool");
        const VkCommandBufferAllocateInfo command_info{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, nullptr,
                                                        pool, VK_COMMAND_BUFFER_LEVEL_PRIMARY, 1};
        check(AllocateCommandBuffers(device, &command_info, &commands), "vkAllocateCommandBuffers");
        const VkFenceCreateInfo fence_info{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
        check(CreateFence(device, &fence_info, nullptr, &fence), "vkCreateFence");
    }
#undef SSNE_VK_INSTANCE_FUNCTIONS
#undef SSNE_VK_DEVICE_FUNCTIONS

    uint32_t memory_type(uint32_t types, VkMemoryPropertyFlags flags) const {
        for (uint32_t i = 0; i < memory.memoryTypeCount; ++i)
            if ((types & (1u << i)) && (memory.memoryTypes[i].propertyFlags & flags) == flags) return i;
        throw std::runtime_error("The graphics device has no suitable memory type");
    }

    void destroy(Image& image) {
        if (image.view) DestroyImageView(device, image.view, nullptr);
        if (image.handle) DestroyImage(device, image.handle, nullptr);
        if (image.memory) FreeMemory(device, image.memory, nullptr);
        image = {};
    }

    void retire(Image& image) {
        if (!image.handle) return;
        if (recording) retired_images.push_back(std::exchange(image, {}));
        else destroy(image);
    }

    void release_temporaries() {
        constexpr VkDeviceSize cache_budget = 64ull * 1024 * 1024;
        VkDeviceSize retained = 0;
        std::erase_if(staging_buffers, [&](UploadBuffer& staging) {
            if (staging.capacity > cache_budget - retained) {
                destroy(staging.buffer);
                return true;
            }
            retained += staging.capacity;
            staging.used = 0;
            return false;
        });
        for (auto& image : retired_images) destroy(image);
        retired_images.clear();
    }

    void create(Image& image, uint32_t width, uint32_t height, VkFormat format, VkImageAspectFlags aspect,
                VkImageUsageFlags usage, uint32_t levels = 1, bool opaque = false,
                VkSampleCountFlagBits samples = VK_SAMPLE_COUNT_1_BIT) {
        image.levels = levels;
        image.extent = {width, height};
        image.aspect = aspect;
        VkImageCreateInfo info{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
        info.imageType = VK_IMAGE_TYPE_2D;
        info.format = format;
        info.extent = {width, height, 1};
        info.mipLevels = levels;
        info.arrayLayers = 1;
        info.samples = samples;
        info.usage = usage;
        check(CreateImage(device, &info, nullptr, &image.handle), "vkCreateImage");
        VkMemoryRequirements requirements{};
        GetImageMemoryRequirements(device, image.handle, &requirements);
        const VkMemoryAllocateInfo allocation{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, nullptr,
            requirements.size, memory_type(requirements.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT)};
        check(AllocateMemory(device, &allocation, nullptr, &image.memory), "vkAllocateMemory (image)");
        check(BindImageMemory(device, image.handle, image.memory, 0), "vkBindImageMemory");
        if (!(usage & (VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT |
                       VK_IMAGE_USAGE_SAMPLED_BIT))) return;
        VkImageViewCreateInfo view{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
        view.image = image.handle;
        view.viewType = VK_IMAGE_VIEW_TYPE_2D;
        view.format = format;
        if (opaque) view.components.a = VK_COMPONENT_SWIZZLE_ONE;
        view.subresourceRange = {aspect, 0, levels, 0, 1};
        check(CreateImageView(device, &view, nullptr, &image.view), "vkCreateImageView");
    }

    void begin() {
        if (recording) return;
        wait_for_submission();
        check(ResetCommandPool(device, pool, 0), "vkResetCommandPool");
        const VkCommandBufferBeginInfo info{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO, nullptr,
                                            VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT};
        check(BeginCommandBuffer(commands, &info), "vkBeginCommandBuffer");
        recording = true;
    }

    void wait_for_submission() {
        if (!in_flight) return;
        check(WaitForFences(device, 1, &fence, VK_TRUE, UINT64_MAX), "vkWaitForFences");
        check(ResetFences(device, 1, &fence), "vkResetFences");
        in_flight = false;
        release_temporaries();
    }

    void flush(bool wait = true) {
        if (!recording) return;
        end_efb_rendering();
        check(EndCommandBuffer(commands), "vkEndCommandBuffer");
        const VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO, nullptr, 0, nullptr, nullptr, 1, &commands};
        check(QueueSubmit(queue, 1, &submit, fence), "vkQueueSubmit");
        recording = false;
        in_flight = true;
        if (wait) wait_for_submission();
    }

    void end_efb_rendering() {
        if (!drawing_efb) return;
        CmdEndRendering(commands);
        drawing_efb = false;
    }

    struct ImageAccess {
        VkPipelineStageFlags stages;
        VkAccessFlags access;
    };

    static ImageAccess image_access(VkImageLayout layout) {
        switch (layout) {
            case VK_IMAGE_LAYOUT_UNDEFINED:
                return {VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, 0};
            case VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL:
                return {VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
                        VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT};
            case VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL:
                return {VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT |
                        VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
                        VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT |
                        VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT};
            case VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL:
                return {VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT};
            case VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL:
                return {VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_READ_BIT};
            case VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL:
                return {VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT};
            default:
                return {VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT};
        }
    }

    void image_barrier(Image& image, VkImageLayout previous, VkImageLayout next, uint32_t first, uint32_t count) {
        const auto src = image_access(previous), dst = image_access(next);
        VkImageMemoryBarrier barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
        barrier.srcAccessMask = src.access;
        barrier.dstAccessMask = dst.access;
        barrier.oldLayout = previous;
        barrier.newLayout = next;
        barrier.srcQueueFamilyIndex = barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        barrier.image = image.handle;
        barrier.subresourceRange = {image.aspect, first, count, 0, 1};
        CmdPipelineBarrier(commands, src.stages, dst.stages, 0, 0, nullptr, 0, nullptr, 1, &barrier);
    }

    void transition(Image& image, VkImageLayout next) {
        if (image.layout == next && (next == VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL ||
                                     next == VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL)) return;
        end_efb_rendering();
        image_barrier(image, image.layout, next, 0, image.levels);
        image.layout = next;
    }

    VkRenderingAttachmentInfo render_attachment(Image& target, VkAttachmentLoadOp load) {
        const auto layout = target.aspect == VK_IMAGE_ASPECT_DEPTH_BIT
            ? VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL : VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
        transition(target, layout);
        return {VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO, nullptr, target.view,
            target.layout, VK_RESOLVE_MODE_NONE, {}, {}, load, VK_ATTACHMENT_STORE_OP_STORE};
    }

    void begin_efb_rendering(VkAttachmentLoadOp load = VK_ATTACHMENT_LOAD_OP_LOAD) {
        if (drawing_efb) return;
        const auto color_info = render_attachment(efb, load);
        auto depth_info = render_attachment(depth, load);
        depth_info.clearValue.depthStencil.depth = 1.f;
        VkRenderingInfo rendering{VK_STRUCTURE_TYPE_RENDERING_INFO};
        rendering.renderArea = {{0, 0}, efb.extent};
        rendering.layerCount = 1;
        rendering.colorAttachmentCount = 1;
        rendering.pColorAttachments = &color_info;
        rendering.pDepthAttachment = &depth_info;
        CmdBeginRendering(commands, &rendering);
        drawing_efb = true;
        bound_draw_pipeline = {};
        draw_scissor_valid = false;
    }

    void clear(const GpuCmd& c) {
        const auto x0 = std::clamp(c.x, 0, EFB_W);
        const auto x1 = int(std::clamp(int64_t(c.x) + c.w, int64_t(0), int64_t(EFB_W)));
        const auto y0 = std::clamp(c.y, 0, EFB_H);
        const auto y1 = int(std::clamp(int64_t(c.y) + c.h, int64_t(0), int64_t(EFB_H)));
        const bool color_clear = c.cu && c.au;
        if (x1 <= x0 || y1 <= y0 || (!color_clear && !c.zu)) return;
        begin_efb_rendering();
        std::array<VkClearAttachment, 2> attachments{};
        uint32_t n = 0;
        if (color_clear) {
            auto& target = attachments[n++];
            target.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
            for (int i = 0; i < 4; ++i)
                target.clearValue.color.float32[i] = float((c.color >> (8 * i)) & 255u) / 255.f;
        }
        if (c.zu) {
            auto& target = attachments[n++];
            target.aspectMask = VK_IMAGE_ASPECT_DEPTH_BIT;
            target.clearValue.depthStencil.depth = float(c.z & 0xFFFFFFu) / 16777215.f;
        }
        const VkClearRect rectangle{{{sx(x0), sy(y0)}, {uint32_t(sx(x1) - sx(x0)), uint32_t(sy(y1 - y0))}}, 0, 1};
        CmdClearAttachments(commands, n, attachments.data(), 1, &rectangle);
    }

    void blit(Image& from, Image& to, const VkOffset3D (&source)[2], const VkOffset3D (&target)[2],
              VkFilter filter) {
        transition(from, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
        transition(to, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
        const auto width = source[1].x - source[0].x;
        const auto height = source[1].y - source[0].y;
        if (width == target[1].x - target[0].x && height == target[1].y - target[0].y) {
            VkImageCopy region{};
            region.srcSubresource = region.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
            region.srcOffset = source[0];
            region.dstOffset = target[0];
            region.extent = {uint32_t(width), uint32_t(height), 1};
            CmdCopyImage(commands, from.handle, from.layout, to.handle, to.layout, 1, &region);
            return;
        }
        VkImageBlit region{};
        region.srcSubresource = region.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        std::copy(std::begin(source), std::end(source), region.srcOffsets);
        std::copy(std::begin(target), std::end(target), region.dstOffsets);
        CmdBlitImage(commands, from.handle, from.layout, to.handle, to.layout, 1, &region, filter);
    }

    // Resolve only the region requested by a GX copy. An unscaled copy can
    // resolve straight into its destination instead of reading a second image.
    void resolve_color(Image& target, VkOffset3D source, VkOffset3D dest, VkExtent3D extent) {
        transition(efb, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
        transition(target, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
        const VkImageSubresourceLayers layer{VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        const VkImageResolve region{layer, source, layer, dest, extent};
        CmdResolveImage(commands, efb.handle, efb.layout, target.handle, target.layout, 1, &region);
        color_resolve_pixels += uint64_t(extent.width) * extent.height;
    }

    void copy_color(Image& target, const VkOffset3D (&source)[2], const VkOffset3D (&dest)[2], VkFilter filter) {
        if (!multisampled()) {
            blit(efb, target, source, dest, filter);
            return;
        }
        const VkExtent3D extent{uint32_t(source[1].x - source[0].x), uint32_t(source[1].y - source[0].y), 1};
        if (extent.width == uint32_t(dest[1].x - dest[0].x) && extent.height == uint32_t(dest[1].y - dest[0].y)) {
            resolve_color(target, source[0], dest[0], extent);
            return;
        }
        if (!resolved_color.handle)
            create(resolved_color, efb.extent.width, efb.extent.height, kColor, VK_IMAGE_ASPECT_COLOR_BIT, kTransfer);
        resolve_color(resolved_color, source[0], source[0], extent);
        blit(resolved_color, target, source, dest, filter);
    }

    // Only the wide-angle pass samples EFB depth. A depth-only rendering
    // instance resolves sample zero without touching the multisampled color.
    Image& depth_for_copy(VkRect2D rect) {
        if (!multisampled()) return depth;
        if (!resolved_depth.handle)
            create(resolved_depth, depth.extent.width, depth.extent.height, kDepth, VK_IMAGE_ASPECT_DEPTH_BIT,
                   VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT);
        auto attachment = render_attachment(depth, VK_ATTACHMENT_LOAD_OP_LOAD);
        transition(resolved_depth, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL);
        attachment.resolveMode = VK_RESOLVE_MODE_SAMPLE_ZERO_BIT;
        attachment.resolveImageView = resolved_depth.view;
        attachment.resolveImageLayout = resolved_depth.layout;
        VkRenderingInfo rendering{VK_STRUCTURE_TYPE_RENDERING_INFO};
        rendering.renderArea = rect;
        rendering.layerCount = 1;
        rendering.pDepthAttachment = &attachment;
        CmdBeginRendering(commands, &rendering);
        CmdEndRendering(commands);
        depth_resolve_pixels += uint64_t(rect.extent.width) * rect.extent.height;
        return resolved_depth;
    }

    void initialize_efb() {
        constexpr auto color_usage = kTransfer | VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
        constexpr auto depth_usage = kTransfer | VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT;
        create(efb, sx(EFB_W), sy(EFB_H), kColor, VK_IMAGE_ASPECT_COLOR_BIT, color_usage, 1, false, applied_samples);
        create(depth, sx(EFB_W), sy(EFB_H), kDepth, VK_IMAGE_ASPECT_DEPTH_BIT, depth_usage, 1, false, applied_samples);
        begin();
        if (multisampled()) {
            begin_efb_rendering(VK_ATTACHMENT_LOAD_OP_CLEAR);
            flush();
            return;
        }
        transition(efb, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
        transition(depth, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
        const VkImageSubresourceRange color_range{efb.aspect, 0, 1, 0, 1}, depth_range{depth.aspect, 0, 1, 0, 1};
        const VkClearColorValue black{};
        const VkClearDepthStencilValue far_depth{1.f, 0};
        CmdClearColorImage(commands, efb.handle, efb.layout, &black, 1, &color_range);
        CmdClearDepthStencilImage(commands, depth.handle, depth.layout, &far_depth, 1, &depth_range);
        flush();
    }

#include "vulkan_gx_draw.inc"
#include "vulkan_gx_hd.inc"
#include "vulkan_gx_shader_cache.inc"

    static void validate(const GpuCmd& c) {
        if (c.type != GpuCmd::COPY_XFB && c.type != GpuCmd::COPY_TEX) return;
        if (c.x < 0 || c.y < 0 || c.w <= 0 || c.h <= 0 || c.x > EFB_W || c.y > EFB_H ||
            c.w > EFB_W - c.x || c.h > EFB_H - c.y)
            throw std::runtime_error("GX copy rectangle is outside the embedded framebuffer");
        if (c.type == GpuCmd::COPY_TEX &&
            (!c.copy_id || c.out_w <= 0 || c.out_h <= 0 || c.out_w > EFB_W || c.out_h > EFB_H))
            throw std::runtime_error("Invalid GX color copy destination");
    }

    static VkDeviceSize copy_bytes(const Image& image) {
        return VkDeviceSize(image.extent.width) * image.extent.height * 4;
    }

    void acquire_copy(Image& image, uint32_t width, uint32_t height, bool converted_copy) {
        auto& pool = available_copies[converted_copy];
        const auto match = std::find_if(pool.begin(), pool.end(), [=](const Image& candidate) {
            return candidate.extent.width == width && candidate.extent.height == height;
        });
        if (match != pool.end()) {
            image = *match;
            pooled_copy_bytes -= copy_bytes(image);
            *match = pool.back();
            pool.pop_back();
            return;
        }
        const auto usage = converted_copy ? VkImageUsageFlags(VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT) : kTransfer;
        create(image, width, height, kColor, VK_IMAGE_ASPECT_COLOR_BIT, usage | VK_IMAGE_USAGE_SAMPLED_BIT);
    }

    void recycle_copy(Image& image, bool converted_copy) {
        constexpr VkDeviceSize budget = 256ull * 1024 * 1024;
        auto& pool = available_copies[converted_copy];
        const auto bytes = copy_bytes(image);
        if (image.handle && pool.size() < 32 && pooled_copy_bytes + bytes <= budget) {
            pool.push_back(std::exchange(image, {}));
            pooled_copy_bytes += bytes;
        } else {
            destroy(image);
        }
    }

    // Called after the previous submission fence and any dropped-frame
    // prerequisites. An overwritten GX destination cannot name its old
    // version in future frames. Keep every input of this frame, including
    // draws recorded before the overwrite and bases of partial copies.
    void recycle_replaced(const GpuFrame& frame) {
        if (copies.empty()) return;
        for (const auto& c : frame.cmds) {
            if (c.type != GpuCmd::COPY_TEX || !c.copy_dst_tag) continue;
            for (auto it = copies.begin(); it != copies.end();) {
                const auto id = it->first;
                if (it->second.dst_tag != c.copy_dst_tag || id >= c.copy_id ||
                    std::any_of(frame.textures.begin(), frame.textures.end(), [id](const auto& texture) {
                        return texture && texture->efb_copy >= 0 && uint64_t(texture->efb_copy) == id;
                    }) ||
                    std::any_of(frame.cmds.begin(), frame.cmds.end(), [id](const GpuCmd& op) {
                        return op.type == GpuCmd::COPY_TEX && op.base_copy_id == id;
                    })) {
                    ++it;
                    continue;
                }
                auto v = converted.lower_bound({id, 0, false});
                while (v != converted.end() && std::get<0>(v->first) == id) {
                    recycle_copy(v->second.image, true);
                    v = converted.erase(v);
                }
                recycle_copy(it->second.image, false);
                it = copies.erase(it);
            }
        }
    }

    bool reuse_targets = [] {
        const auto* v = std::getenv("SSNE_VK_TARGETS");
        return !v || std::strcmp(v, "0") != 0;
    }();

    void trim_texture_cache() {
        const auto evict = [this](auto& textures, uint64_t age, auto release) {
            for (auto it = textures.begin(); it != textures.end();) {
                if (render_frame - it->second.used > age) {
                    release(it->second.image);
                    it = textures.erase(it);
                } else ++it;
            }
        };
        // GX keeps copy IDs in its texture cache across frames. Pool only expired copies,
        // after their last submission has completed.
        evict(copies, 30, [this](Image& image) { recycle_copy(image, false); });
        evict(converted, 30, [this](Image& image) { recycle_copy(image, true); });
        if (render_frame % 30 == 0) evict(uploaded, 240, [this](Image& image) { destroy(image); });
    }

    unsigned shader_for(const GpuState& state, const GpuCmd& c, const std::filesystem::path& shaders) {
        program_key(shader_key, state.cfg, c.ntex, c.zsnap, state.vcfg);
        const auto cached = shader_keys.find(shader_key);
        if (cached != shader_keys.end()) return cached->second;
        auto source = draw_shaders(state, c.ntex, c.zsnap);
        const auto [it, added] = shader_ids.try_emplace({source.vertex, source.fragment}, unsigned(shader_ids.size()));
        if (added) {
            shader_modules.emplace_back();
            if (compiler.empty()) {
                const auto path = shaders / ("gx-" + std::to_string(it->second + 1));
                shader_modules.back().first = shader_module(path.string() + ".vert.spv");
                shader_modules.back().second = shader_module(path.string() + ".frag.spv");
            } else {
                shader_modules.back().first = compile_shader(source.vertex, "vert");
                shader_modules.back().second = compile_shader(source.fragment, "frag");
            }
        }
        shader_keys.emplace(shader_key, it->second);
        return it->second;
    }

    void execute(const GpuFrame& frame, const std::filesystem::path& shaders, bool wait = true) {
        wait_for_submission();
        for (const auto& earlier : frame.prerequisites)
            if (earlier) execute(*earlier, shaders);
        size_t draw_count = 0;
        for (const auto& c : frame.cmds) {
            validate(c);
            draw_count += c.type == GpuCmd::DRAW;
        }
        const bool live = !compiler.empty();
        if (live) {
            // Only the live, top-level submit owns the complete dependency list.
            if (!wait && reuse_targets) recycle_replaced(frame);
            trim_texture_cache();
            if (hd_settings.enabled) trim_hd_cache();
        }
        if (draw_count && !live && shaders.empty())
            throw std::runtime_error("GX draw replay needs the compiled Vulkan shaders for this frame");
        if (!std::isfinite(frame.wide) || frame.wide < 1.f || frame.wide > 3.f)
            throw std::runtime_error("Invalid aspect factor in the GX capture");
        if (wide != frame.wide || applied_scale != scale || applied_native_height != native_height || applied_samples != samples) {
            wide = frame.wide;
            applied_scale = scale;
            applied_native_height = native_height;
            applied_samples = samples;
            destroy(efb);
            destroy(depth);
            destroy(resolved_color);
            destroy(resolved_depth);
            initialize_efb();
        }
        for (auto pool : descriptor_pools)
            check(ResetDescriptorPool(device, pool, 0), "vkResetDescriptorPool");
        draw_sets.clear();
        descriptor_pool_index = descriptors_used = 0;
        batching_frame = true;
        begin();
        if (hd_settings.enabled) {
            drain_hd_uploads();
            update_a114_sky();
        }
        if (draw_count) {
            const bool may_split_sky = a94_sky_active || a114_sky_images.front();
            prepare_draws(frame, shaders, may_split_sky ? draw_count * 3 : draw_count);
        }
        WideAngleProjection frame_projection{};
        for (const auto& c : frame.cmds) {
            switch (c.type) {
                case GpuCmd::DRAW: {
                    const auto& state = frame.states.at(c.state);
                    draw_with_sky(frame, c, shader_for(state, c, shaders));
                    break;
                }
                case GpuCmd::CLEAR:
                    if (c.cu != c.au) masked_clear(c);
                    clear(c);
                    break;
                case GpuCmd::COPY_XFB:
                    displayed_projection = frame_projection;
                    [[fallthrough]];
                case GpuCmd::COPY_TEX:
                    copy_efb(c, shaders);
                    break;
                case GpuCmd::WIDE_ANGLE: {
                    if (!draw_layout) initialize_draw_layouts(shaders);
                    const auto projection = apply_wide_angle(c, frame);
                    if (c.w >= EFB_W - 2 && c.h >= 400) frame_projection = projection;
                    break;
                }
            }
        }
        // The window submits its sampling pass to this same queue. Allow it to
        // record and submit while GX is running, and keep the GX resources
        // alive until the fence before the next recording or readback.
        flush(wait);
        batching_frame = false;
        if (!live && draw_count) destroy_draw_resources();
        ++render_frame;
    }

    void copy_efb(const GpuCmd& c, const std::filesystem::path& shaders) {
        const bool xfb = c.type == GpuCmd::COPY_XFB;
        Image& target = xfb ? display : copies[c.copy_id].image;
        if (!xfb) {
            auto& resident = copies.at(c.copy_id);
            resident.used = render_frame;
            resident.dst_tag = c.copy_dst_tag;
        }
        const bool composite = c.base_copy_id != 0;
        const int x = composite ? sx(c.dst_col) : 0, y = composite ? sy(c.dst_row) : 0;
        const bool downsample = xfb && supersample;
        const int output_divisor = downsample ? 2 : 1;
        const int w = xfb ? (sx(c.x + c.w) - sx(c.x)) / output_divisor : sx(composite ? c.base_w : c.out_w);
        const int h = xfb ? (sy(c.y + c.h) - sy(c.y)) / output_divisor : sy(composite ? c.base_h : c.out_h);
        const int end_x = xfb || !composite ? w : std::min(w, sx(c.dst_col + c.out_w));
        const int end_y = xfb || !composite ? h : std::min(h, sy(c.dst_row + c.out_h));
        if (w <= 0 || h <= 0 || w > sx(EFB_W) || h > sy(EFB_H) || x < 0 || y < 0 || end_x <= x || end_y <= y)
            throw std::runtime_error("Invalid GX texture copy region");
        if (!target.handle || target.extent.width != uint32_t(w) || target.extent.height != uint32_t(h)) {
            retire(target);
            if (xfb) {
                create(target, w, h, kColor, VK_IMAGE_ASPECT_COLOR_BIT, kTransfer | VK_IMAGE_USAGE_SAMPLED_BIT, 1, true);
                ++display_generation;
            } else {
                acquire_copy(target, w, h, false);
            }
        }
        const VkOffset3D source[]{{sx(c.x), sy(c.y), 0}, {sx(c.x + c.w), sy(c.y + c.h), 1}};
        const VkOffset3D dest[]{{x, y, 0}, {end_x, end_y, 1}};
        begin();
        if (composite) {
            transition(target, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
            const VkClearColorValue black{};
            const VkImageSubresourceRange range{target.aspect, 0, 1, 0, 1};
            CmdClearColorImage(commands, target.handle, target.layout, &black, 1, &range);
            if (auto base = copies.find(c.base_copy_id); base != copies.end() && &base->second.image != &target) {
                base->second.used = render_frame;
                auto& source_image = base->second.image;
                const VkOffset3D rect[]{{0, 0, 0},
                    {std::min(w, int(source_image.extent.width)), std::min(h, int(source_image.extent.height)), 1}};
                blit(source_image, target, rect, rect, VK_FILTER_NEAREST);
            }
        }
        copy_color(target, source, dest, downsample || (c.half && !xfb) ? VK_FILTER_LINEAR : VK_FILTER_NEAREST);
        if (xfb) {
            if (presented_fxaa != fxaa) ++display_generation;
            presented_fxaa = fxaa;
            if (fxaa) {
                if (!draw_layout) initialize_draw_layouts(shaders);
                if (!fxaa_fs) fxaa_fs = compiler.empty() ? shader_module(shaders / "fxaa.frag.spv")
                                                        : compile_shader(fxaa_fragment_shader(), "frag");
                if (!fxaa_display.handle || fxaa_display.extent.width != uint32_t(w) ||
                    fxaa_display.extent.height != uint32_t(h)) {
                    retire(fxaa_display);
                    create(fxaa_display, w, h, kColor, VK_IMAGE_ASPECT_COLOR_BIT,
                           kTransfer | VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT);
                    ++display_generation;
                }
                texture_pass(target, fxaa_display, {{0, 0}, target.extent}, 4, nullptr, 0);
            } else {
                transition(target, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
                retire(fxaa_display);
            }
            display_scale = applied_native_height ? std::max(1, int(std::lround(raster_scale()))) : applied_scale;
        }
    }

    TextureView view(Image& image, uint64_t generation) {
        if (!image.handle) return {};
        if (image.layout != VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL) {
            begin();
            transition(image, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
            flush();
        }
        return {sampler(4, true, 0, 0, image.levels), image.view, image.layout,
                image.extent.width, image.extent.height, generation};
    }

    std::vector<uint32_t> read(Image& image, int& width, int& height) {
        wait_for_submission();
        width = int(image.extent.width);
        height = int(image.extent.height);
        if (!image.handle) return {};
        std::vector<uint32_t> pixels(size_t(width) * height);
        const VkDeviceSize bytes = pixels.size() * sizeof(uint32_t);
        Buffer staging{};
        try {
            const VkBufferCreateInfo info{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, nullptr, 0, bytes,
                                           VK_BUFFER_USAGE_TRANSFER_DST_BIT};
            check(CreateBuffer(device, &info, nullptr, &staging.handle), "vkCreateBuffer");
            VkMemoryRequirements req{};
            GetBufferMemoryRequirements(device, staging.handle, &req);
            const VkMemoryAllocateInfo allocation{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, nullptr, req.size,
                memory_type(req.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT)};
            check(AllocateMemory(device, &allocation, nullptr, &staging.memory), "vkAllocateMemory (readback)");
            check(BindBufferMemory(device, staging.handle, staging.memory, 0), "vkBindBufferMemory");
            begin();
            const auto previous_layout = image.layout;
            transition(image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
            VkBufferImageCopy copy{};
            copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
            copy.imageExtent = {image.extent.width, image.extent.height, 1};
            CmdCopyImageToBuffer(commands, image.handle, image.layout, staging.handle, 1, &copy);
            transition(image, previous_layout);
            flush();
            void* mapped = nullptr;
            check(MapMemory(device, staging.memory, 0, bytes, 0, &mapped), "vkMapMemory");
            std::memcpy(pixels.data(), mapped, size_t(bytes));
            UnmapMemory(device, staging.memory);
        } catch (...) {
            if (staging.handle) DestroyBuffer(device, staging.handle, nullptr);
            if (staging.memory) FreeMemory(device, staging.memory, nullptr);
            throw;
        }
        DestroyBuffer(device, staging.handle, nullptr);
        FreeMemory(device, staging.memory, nullptr);
        return pixels;
    }
};

Replay::Replay(bool validation) : impl_(std::make_unique<Impl>()) {
    impl_->open(validation);
    impl_->initialize_efb();
}
Replay::Replay(bool validation, void* window, const std::filesystem::path& shader_compiler,
               const std::filesystem::path& shader_cache) : impl_(std::make_unique<Impl>()) {
    if (!std::filesystem::is_regular_file(shader_compiler))
        throw std::runtime_error("The Vulkan shader compiler is missing from VulkanNative");
    impl_->compiler = std::filesystem::absolute(shader_compiler);
    impl_->shader_cache = std::filesystem::absolute(shader_cache);
    std::filesystem::create_directories(impl_->shader_cache);
    impl_->load_shader_library(impl_->compiler.parent_path() / "gx-shaders.bin");
    impl_->open(validation, static_cast<HWND>(window));
    impl_->initialize_efb();
}
Replay::~Replay() {
    if (!impl_->compiler.empty()) hd_sky::vulkan_capture_raw_positions.store(false, std::memory_order_relaxed);
}
Device Replay::device() const {
    return {impl_->instance, impl_->physical, impl_->device, impl_->queue, impl_->queue_family, impl_->surface};
}
PFN_vkVoidFunction Replay::proc(const char* name) const {
    // Instance-dispatch functions must bypass vkGetDeviceProcAddr.
    if (!std::strncmp(name,"vkGetPhysicalDevice",sizeof("vkGetPhysicalDevice")-1) ||
        !std::strcmp(name,"vkDestroySurfaceKHR"))
        return impl_->get_instance(impl_->instance,name);
    if (impl_->device && impl_->get_device)
        if (auto proc = impl_->get_device(impl_->device, name)) return proc;
    return impl_->get_instance(impl_->instance, name);
}
TextureView Replay::display_view() { return impl_->view(impl_->presentation_image(), impl_->display_generation); }
WideAngleProjection Replay::display_projection() const { return impl_->displayed_projection; }
TextureView Replay::create_texture(uint32_t width, uint32_t height, const void* rgba) {
    if (!width || !height || !rgba || width > 4096 || height > 4096) return {};
    Image image{};
    try {
        impl_->upload(image, width, height, static_cast<const uint32_t*>(rgba));
        auto view = impl_->view(image, 0);
        impl_->ui_textures.emplace(image.view, image);
        return view;
    } catch (...) {
        impl_->destroy(image);
        throw;
    }
}
void Replay::destroy_texture(TextureView view) {
    const auto found = impl_->ui_textures.find(view.view);
    if (found != impl_->ui_textures.end()) {
        impl_->destroy(found->second);
        impl_->ui_textures.erase(found);
    }
}
void Replay::set_scale(int scale, int native_height, bool supersample) {
    impl_->scale = std::clamp(scale, 1, 8);
    impl_->native_height = std::clamp(native_height, 0, 448 * 8);
    impl_->supersample = supersample;
}
int Replay::scale() const { return impl_->display_scale; }
void Replay::set_anisotropy(int level) {
    impl_->anisotropy = int(std::bit_floor(unsigned(std::clamp(level, 1, impl_->max_anisotropy))));
}
int Replay::anisotropy() const { return impl_->anisotropy; }
void Replay::set_antialiasing(unsigned samples, bool fxaa) {
    auto active = VK_SAMPLE_COUNT_1_BIT;
    for (unsigned count : {8u, 4u, 2u})
        if (samples >= count && (impl_->supported_samples & count)) { active = VkSampleCountFlagBits(count); break; }
    if (impl_->samples != active || impl_->fxaa != fxaa)
        std::fprintf(stderr, "[vulkan] anti-aliasing FXAA=%d MSAA=%ux (requested %ux)\n", fxaa, unsigned(active), samples);
    impl_->samples = active;
    impl_->fxaa = fxaa;
}
unsigned Replay::msaa() const { return unsigned(impl_->samples); }
void Replay::set_player_views(bool enabled, float fov) { impl_->player_views = enabled; impl_->fov = fov; }
const std::string& Replay::gpu_name() const { return impl_->name; }
void Replay::execute(const GpuFrame& frame, const std::filesystem::path& shaders) {
    impl_->execute(frame, shaders);
}
void Replay::submit(const GpuFrame& frame) {
    impl_->execute(frame, {}, false);
}
void Replay::set_hd_textures(const hd::TextureSettings& settings, PromptPainter paint_prompts) {
    impl_->configure_hd(settings, paint_prompts);
}
std::vector<uint32_t> Replay::read_display(int& width, int& height) {
    auto pixels = impl_->read(impl_->presentation_image(), width, height);
    for (auto& p : pixels) p |= 0xFF000000u;
    return pixels;
}
std::vector<uint32_t> Replay::read_copy(uint64_t id, int& width, int& height) {
    const auto copy = impl_->copies.find(id);
    if (copy == impl_->copies.end()) throw std::runtime_error("GX texture copy has not been produced");
    return impl_->read(copy->second.image, width, height);
}

} // namespace ssne::gx::vulkan

