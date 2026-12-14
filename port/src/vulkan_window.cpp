#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <SDL.h>
#include <SDL_syswm.h>
#include <SDL_vulkan.h>
#include <imgui.h>
#include <imgui_impl_vulkan.h>

#include "vulkan_window.h"
#include "../../runtime/src/gx/gx_gpu_frame.h"
#include "../../runtime/src/gx/hd_texture_runtime.h"
#include "../../runtime/src/gx/vulkan_gx_replay.h"
#include "ssne/gx.h"
#include "ssne/gx_gpu.h"
#include "ssne/movie_presentation.h"

#include <algorithm>
#include <cstring>
#include <map>
#include <stdexcept>
#include <utility>

namespace port {
namespace {
namespace gx = ssne::gx;

void check_vk(VkResult result) {
    if (result != VK_SUCCESS) throw std::runtime_error("Vulkan presentation failed (VkResult " + std::to_string(result) + ")");
}

template <typename F>
void load(F& target, const gx::vulkan::Replay& gpu, const char* name) {
    target = reinterpret_cast<F>(gpu.proc(name));
    if (!target) throw std::runtime_error(std::string("Vulkan presentation function missing: ") + name);
}

void* native_window(SDL_Window* window) {
    SDL_SysWMinfo info{};
    SDL_VERSION(&info.version);
    if (!SDL_GetWindowWMInfo(window, &info) || info.subsystem != SDL_SYSWM_WINDOWS)
        throw std::runtime_error("Cannot get the Win32 Vulkan window");
    return info.info.win.window;
}

uint64_t texture_id(VkDescriptorSet descriptor) {
    return uint64_t(reinterpret_cast<uintptr_t>(descriptor));
}

} // namespace

struct VulkanWindow::Impl {
    gx::vulkan::Replay gpu;
    gx::vulkan::Device vk;
    VkSurfaceFormatKHR format{};
    VkExtent2D extent{};
    VkSwapchainKHR swapchain{};
    VkCommandPool pool{};
    VkCommandBuffer command{};
    VkDescriptorPool imgui_pool{};
    VkFence fence{};
    VkSemaphore acquired{};
    bool vsync = true, need_swapchain = true, ui_ready = false, can_capture = false;
    struct Backbuffer {
        VkImage image{};
        VkImageView view{};
        VkSemaphore ready{};
        VkImageLayout layout = VK_IMAGE_LAYOUT_UNDEFINED;
    };
    std::vector<Backbuffer> images;
    std::map<VkDescriptorSet, gx::vulkan::TextureView> ui_textures;
    VkDescriptorSet game_descriptor{};
    uint64_t game_generation = 0;
    VulkanGameImage game;
    VkBuffer staging{};
    VkDeviceMemory staging_memory{};
    VkDeviceSize staging_capacity{};
    int capture_width = 0, capture_height = 0;
    std::vector<uint32_t> capture_pixels;

#define PORT_VK_FUNCTIONS(F) \
    F(GetPhysicalDeviceSurfaceFormatsKHR) F(GetPhysicalDeviceSurfaceCapabilitiesKHR) F(GetPhysicalDeviceSurfacePresentModesKHR) \
    F(GetPhysicalDeviceMemoryProperties) F(CreateSwapchainKHR) F(DestroySwapchainKHR) F(GetSwapchainImagesKHR) \
    F(AcquireNextImageKHR) F(QueuePresentKHR) F(DeviceWaitIdle) F(QueueSubmit) \
    F(CreateImageView) F(DestroyImageView) F(CreateSemaphore) F(DestroySemaphore) F(CreateFence) F(DestroyFence) \
    F(WaitForFences) F(ResetFences) F(CreateCommandPool) F(DestroyCommandPool) F(ResetCommandPool) \
    F(AllocateCommandBuffers) F(BeginCommandBuffer) F(EndCommandBuffer) F(CmdPipelineBarrier) \
    F(CmdBeginRendering) F(CmdEndRendering) F(CreateDescriptorPool) F(DestroyDescriptorPool) \
    F(CreateBuffer) F(DestroyBuffer) F(GetBufferMemoryRequirements) F(AllocateMemory) F(FreeMemory) \
    F(BindBufferMemory) F(MapMemory) F(UnmapMemory) F(CmdCopyImageToBuffer)
#define PORT_VK_DECLARE(fn) PFN_vk##fn fn = nullptr;
    PORT_VK_FUNCTIONS(PORT_VK_DECLARE)
#undef PORT_VK_DECLARE

    Impl(SDL_Window* window, const std::filesystem::path& compiler, const std::filesystem::path& cache, bool validation)
        : gpu(validation, native_window(window), compiler, cache), vk(gpu.device()) {}

    void start(SDL_Window* window, bool sync) {
#define PORT_VK_LOAD(fn) load(fn, gpu, "vk" #fn);
        PORT_VK_FUNCTIONS(PORT_VK_LOAD)
#undef PORT_VK_LOAD
        if (!ImGui_ImplVulkan_LoadFunctions([](const char* name, void* context) {
            auto& replay = *static_cast<gx::vulkan::Replay*>(context);
            if (!strcmp(name, "vkCmdBeginRenderingKHR")) return replay.proc("vkCmdBeginRendering");
            if (!strcmp(name, "vkCmdEndRenderingKHR")) return replay.proc("vkCmdEndRendering");
            return replay.proc(name);
        }, &gpu)) throw std::runtime_error("The Vulkan ImGui entry points are unavailable");

        uint32_t count = 0;
        check_vk(GetPhysicalDeviceSurfaceFormatsKHR(vk.physical, vk.surface, &count, nullptr));
        std::vector<VkSurfaceFormatKHR> choices(count);
        check_vk(GetPhysicalDeviceSurfaceFormatsKHR(vk.physical, vk.surface, &count, choices.data()));
        for (auto preferred : {VK_FORMAT_R8G8B8A8_UNORM, VK_FORMAT_B8G8R8A8_UNORM}) {
            const auto match = std::find_if(choices.begin(), choices.end(), [preferred](const auto& candidate) {
                return candidate.format == preferred && candidate.colorSpace == VK_COLOR_SPACE_SRGB_NONLINEAR_KHR;
            });
            if (match != choices.end()) { format = *match; break; }
        }
        if (format.format == VK_FORMAT_UNDEFINED) throw std::runtime_error("No supported RGBA8 Vulkan window format");

        const VkCommandPoolCreateInfo pool_info{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO, nullptr, 0, vk.family};
        check_vk(CreateCommandPool(vk.device, &pool_info, nullptr, &pool));
        const VkCommandBufferAllocateInfo alloc{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, nullptr,
                                                pool, VK_COMMAND_BUFFER_LEVEL_PRIMARY, 1};
        check_vk(AllocateCommandBuffers(vk.device, &alloc, &command));
        const VkFenceCreateInfo fence_info{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
        check_vk(CreateFence(vk.device, &fence_info, nullptr, &fence));
        const VkSemaphoreCreateInfo semaphore_info{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
        check_vk(CreateSemaphore(vk.device, &semaphore_info, nullptr, &acquired));
        const VkDescriptorPoolSize slots{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 512};
        const VkDescriptorPoolCreateInfo descriptors{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO, nullptr,
            VK_DESCRIPTOR_POOL_CREATE_FREE_DESCRIPTOR_SET_BIT, slots.descriptorCount, 1, &slots};
        check_vk(CreateDescriptorPool(vk.device, &descriptors, nullptr, &imgui_pool));
        if (!resize(window, sync)) throw std::runtime_error("The Vulkan window has no drawable area");

        ImGui_ImplVulkan_InitInfo ui{};
        ui.Instance = vk.instance;
        ui.PhysicalDevice = vk.physical;
        ui.Device = vk.device;
        ui.QueueFamily = vk.family;
        ui.Queue = vk.queue;
        ui.DescriptorPool = imgui_pool;
        ui.MinImageCount = 2;
        ui.ImageCount = uint32_t(images.size());
        ui.UseDynamicRendering = true;
        ui.PipelineRenderingCreateInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO;
        ui.PipelineRenderingCreateInfo.colorAttachmentCount = 1;
        ui.PipelineRenderingCreateInfo.pColorAttachmentFormats = &format.format;
        ui.CheckVkResultFn = check_vk;
        if (!ImGui_ImplVulkan_Init(&ui)) throw std::runtime_error("Vulkan ImGui initialization failed");
        ui_ready = true;
    }

    ~Impl() {
        if (DeviceWaitIdle) DeviceWaitIdle(vk.device);
        if (ui_ready) ImGui_ImplVulkan_Shutdown();
        if (imgui_pool) DestroyDescriptorPool(vk.device, imgui_pool, nullptr);
        destroy_swapchain();
        if (acquired) DestroySemaphore(vk.device, acquired, nullptr);
        if (fence) DestroyFence(vk.device, fence, nullptr);
        if (pool) DestroyCommandPool(vk.device, pool, nullptr);
        if (staging) DestroyBuffer(vk.device, staging, nullptr);
        if (staging_memory) FreeMemory(vk.device, staging_memory, nullptr);
    }

    void destroy_swapchain() {
        for (auto& image : images) {
            if (image.ready) DestroySemaphore(vk.device, image.ready, nullptr);
            if (image.view) DestroyImageView(vk.device, image.view, nullptr);
        }
        images.clear();
        if (swapchain) DestroySwapchainKHR(vk.device, std::exchange(swapchain, {}), nullptr);
    }

    bool resize(SDL_Window* window, bool sync) {
        int w = 0, h = 0;
        SDL_Vulkan_GetDrawableSize(window, &w, &h);
        if (w <= 0 || h <= 0) return false;
        if (!need_swapchain && vsync == sync && extent.width == uint32_t(w) && extent.height == uint32_t(h))
            return true;
        check_vk(DeviceWaitIdle(vk.device));
        VkSurfaceCapabilitiesKHR caps{};
        check_vk(GetPhysicalDeviceSurfaceCapabilitiesKHR(vk.physical, vk.surface, &caps));
        if (!caps.currentExtent.width || !caps.currentExtent.height) return false;
        extent = caps.currentExtent;
        if (extent.width == UINT32_MAX)
            extent = {std::clamp(uint32_t(w), caps.minImageExtent.width, caps.maxImageExtent.width),
                      std::clamp(uint32_t(h), caps.minImageExtent.height, caps.maxImageExtent.height)};
        uint32_t count = 0;
        check_vk(GetPhysicalDeviceSurfacePresentModesKHR(vk.physical, vk.surface, &count, nullptr));
        std::vector<VkPresentModeKHR> modes(count);
        check_vk(GetPhysicalDeviceSurfacePresentModesKHR(vk.physical, vk.surface, &count, modes.data()));
        const auto has = [&](VkPresentModeKHR mode) { return std::find(modes.begin(), modes.end(), mode) != modes.end(); };
        const auto present_mode = sync ? VK_PRESENT_MODE_FIFO_KHR : has(VK_PRESENT_MODE_IMMEDIATE_KHR) ?
            VK_PRESENT_MODE_IMMEDIATE_KHR : has(VK_PRESENT_MODE_MAILBOX_KHR) ? VK_PRESENT_MODE_MAILBOX_KHR : VK_PRESENT_MODE_FIFO_KHR;
        auto alpha_flags = uint32_t(caps.supportedCompositeAlpha);
        const auto alpha = VkCompositeAlphaFlagBitsKHR(alpha_flags & (~alpha_flags + 1));
        uint32_t image_count = std::max(caps.minImageCount, 3u);
        if (caps.maxImageCount) image_count = std::min(image_count, caps.maxImageCount);
        if (image_count < 2) throw std::runtime_error("Vulkan swapchain allows fewer than two images");
        can_capture = (caps.supportedUsageFlags & VK_IMAGE_USAGE_TRANSFER_SRC_BIT) != 0;
        const VkSwapchainCreateInfoKHR info{VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR, nullptr, 0, vk.surface,
            image_count, format.format, format.colorSpace, extent, 1,
            VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | (can_capture ? VK_IMAGE_USAGE_TRANSFER_SRC_BIT : VkImageUsageFlags(0)),
            VK_SHARING_MODE_EXCLUSIVE, 0, nullptr, caps.currentTransform, alpha, present_mode, VK_TRUE, swapchain};
        VkSwapchainKHR replacement{};
        check_vk(CreateSwapchainKHR(vk.device, &info, nullptr, &replacement));
        destroy_swapchain();
        swapchain = replacement;
        check_vk(GetSwapchainImagesKHR(vk.device, swapchain, &count, nullptr));
        std::vector<VkImage> backbuffers(count);
        check_vk(GetSwapchainImagesKHR(vk.device, swapchain, &count, backbuffers.data()));
        images.resize(count);
        const VkSemaphoreCreateInfo semaphore{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
        for (uint32_t i = 0; i < count; ++i) {
            images[i].image = backbuffers[i];
            VkImageViewCreateInfo view{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
            view.image = backbuffers[i];
            view.viewType = VK_IMAGE_VIEW_TYPE_2D;
            view.format = format.format;
            view.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
            check_vk(CreateImageView(vk.device, &view, nullptr, &images[i].view));
            check_vk(CreateSemaphore(vk.device, &semaphore, nullptr, &images[i].ready));
        }
        vsync = sync;
        need_swapchain = false;
        return true;
    }

    bool submit_gx(bool player_views, float fov) {
        auto frame = gx::gpu_take_frame();
        if (!frame) return false;
        gpu.set_player_views(player_views, fov);
        gpu.set_hd_textures(gx::hd::texture_settings(), gx::paint_hd_prompts);
        gpu.submit(*frame);
        auto display = gpu.display_view();
        if (display && (!game_descriptor || game_generation != display.generation)) {
            if (game_descriptor) ImGui_ImplVulkan_RemoveTexture(game_descriptor);
            game_descriptor = ImGui_ImplVulkan_AddTexture(display.sampler, display.view, display.layout);
            game_generation = display.generation;
        }
        if (display)
            game = {texture_id(game_descriptor),frame->seq,int(display.width),int(display.height),frame->wide,gpu.scale()};
        ssne::movie_presentation::displayed_gpu = frame->movie;
        ssne::gpu_renderer_set_wide_angle_projection(gpu.display_projection());
        gx::gpu_recycle_frame(std::move(frame));
        return bool(display);
    }

    void transition(Backbuffer& image, VkImageLayout next, VkAccessFlags src, VkAccessFlags dst,
                    VkPipelineStageFlags src_stage, VkPipelineStageFlags dst_stage) {
        VkImageMemoryBarrier barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
        barrier.srcAccessMask = src;
        barrier.dstAccessMask = dst;
        barrier.oldLayout = image.layout;
        barrier.newLayout = next;
        barrier.srcQueueFamilyIndex = barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        barrier.image = image.image;
        barrier.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        CmdPipelineBarrier(command, src_stage, dst_stage, 0, 0, nullptr, 0, nullptr, 1, &barrier);
        image.layout = next;
    }

    void capture_buffer() {
        const VkDeviceSize bytes = VkDeviceSize(extent.width) * extent.height * 4;
        if (staging_capacity >= bytes) return;
        if (staging) DestroyBuffer(vk.device, std::exchange(staging, {}), nullptr);
        if (staging_memory) FreeMemory(vk.device, std::exchange(staging_memory, {}), nullptr);
        const VkBufferCreateInfo info{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, nullptr, 0, bytes,
                                        VK_BUFFER_USAGE_TRANSFER_DST_BIT};
        check_vk(CreateBuffer(vk.device, &info, nullptr, &staging));
        VkMemoryRequirements req{};
        GetBufferMemoryRequirements(vk.device, staging, &req);
        VkPhysicalDeviceMemoryProperties memory{};
        GetPhysicalDeviceMemoryProperties(vk.physical, &memory);
        constexpr auto flags = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
        uint32_t index = 0;
        while (index < memory.memoryTypeCount && (!(req.memoryTypeBits & (1u << index)) ||
               (memory.memoryTypes[index].propertyFlags & flags) != flags)) ++index;
        if (index == memory.memoryTypeCount) throw std::runtime_error("Vulkan screenshot memory is unavailable");
        const VkMemoryAllocateInfo allocation{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, nullptr, req.size, index};
        check_vk(AllocateMemory(vk.device, &allocation, nullptr, &staging_memory));
        check_vk(BindBufferMemory(vk.device, staging, staging_memory, 0));
        staging_capacity = bytes;
    }

    void render(SDL_Window* window, ImDrawData* draw, bool sync, bool want_capture) {
        if (want_capture) { capture_pixels.clear(); capture_width = capture_height = 0; }
        if (!resize(window, sync)) return;
        const bool capture = want_capture && can_capture;
        if (capture) capture_buffer();
        uint32_t index = 0;
        const auto status = AcquireNextImageKHR(vk.device, swapchain, 500000000, acquired, {}, &index);
        if (status == VK_ERROR_OUT_OF_DATE_KHR) { need_swapchain = true; return; }
        if (status == VK_TIMEOUT || status == VK_NOT_READY) return;
        if (status != VK_SUBOPTIMAL_KHR) check_vk(status);
        else need_swapchain = true;
        auto& frame = images.at(index);
        check_vk(ResetCommandPool(vk.device, pool, 0));
        const VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO, nullptr,
                                              VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT};
        check_vk(BeginCommandBuffer(command, &begin));
        transition(frame, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, 0, VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
                   VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT);
        VkRenderingAttachmentInfo color{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
        color.imageView = frame.view;
        color.imageLayout = frame.layout;
        color.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
        color.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
        color.clearValue.color.float32[3] = 1.f;
        VkRenderingInfo rendering{VK_STRUCTURE_TYPE_RENDERING_INFO};
        rendering.renderArea = {{0, 0}, extent};
        rendering.layerCount = 1;
        rendering.colorAttachmentCount = 1;
        rendering.pColorAttachments = &color;
        CmdBeginRendering(command, &rendering);
        ImGui_ImplVulkan_RenderDrawData(draw, command);
        CmdEndRendering(command);
        if (capture) {
            transition(frame, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
                       VK_ACCESS_TRANSFER_READ_BIT, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT);
            VkBufferImageCopy copy{};
            copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
            copy.imageExtent = {extent.width, extent.height, 1};
            CmdCopyImageToBuffer(command, frame.image, frame.layout, staging, 1, &copy);
        }
        transition(frame, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR, capture ? VK_ACCESS_TRANSFER_READ_BIT : VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
                   0, capture ? VK_PIPELINE_STAGE_TRANSFER_BIT : VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
                   VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT);
        check_vk(EndCommandBuffer(command));
        const VkPipelineStageFlags wait_stage = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
        const VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO, nullptr, 1, &acquired, &wait_stage,
                                   1, &command, 1, &frame.ready};
        check_vk(QueueSubmit(vk.queue, 1, &submit, fence));
        const VkPresentInfoKHR present{VK_STRUCTURE_TYPE_PRESENT_INFO_KHR, nullptr, 1, &frame.ready, 1, &swapchain, &index};
        const auto presented = QueuePresentKHR(vk.queue, &present);
        check_vk(WaitForFences(vk.device, 1, &fence, VK_TRUE, UINT64_MAX));
        check_vk(ResetFences(vk.device, 1, &fence));
        if (presented == VK_ERROR_OUT_OF_DATE_KHR || presented == VK_SUBOPTIMAL_KHR) need_swapchain = true;
        else check_vk(presented);
        if (capture) {
            capture_width = int(extent.width);
            capture_height = int(extent.height);
            capture_pixels.resize(size_t(extent.width) * extent.height);
            const auto bytes = capture_pixels.size() * sizeof(uint32_t);
            void* data = nullptr;
            check_vk(MapMemory(vk.device, staging_memory, 0, bytes, 0, &data));
            std::memcpy(capture_pixels.data(), data, bytes);
            UnmapMemory(vk.device, staging_memory);
            if (format.format == VK_FORMAT_B8G8R8A8_UNORM)
                for (auto& p : capture_pixels) p = (p & 0xFF00FF00u) | ((p & 255) << 16) | ((p >> 16) & 255);
        }
    }
#undef PORT_VK_FUNCTIONS
};

VulkanWindow::VulkanWindow(SDL_Window* window, const std::filesystem::path& compiler,
                           const std::filesystem::path& cache, bool validation, bool vsync)
    : impl_(std::make_unique<Impl>(window, compiler, cache, validation)) { impl_->start(window, vsync); }
VulkanWindow::~VulkanWindow() = default;
const std::string& VulkanWindow::gpu_name() const { return impl_->gpu.gpu_name(); }
bool VulkanWindow::run_gx(bool player_views, float fov) { return impl_->submit_gx(player_views, fov); }
void VulkanWindow::set_scale(int scale, int native_height, bool supersample) {
    impl_->gpu.set_scale(scale, native_height, supersample);
}
void VulkanWindow::set_anisotropy(int level) { impl_->gpu.set_anisotropy(level); }
void VulkanWindow::set_antialiasing(unsigned samples, bool fxaa) { impl_->gpu.set_antialiasing(samples, fxaa); }
unsigned VulkanWindow::msaa() const { return impl_->gpu.msaa(); }
int VulkanWindow::anisotropy() const { return impl_->gpu.anisotropy(); }
VulkanGameImage VulkanWindow::game_image() const { return impl_->game; }
std::vector<uint32_t> VulkanWindow::read_game(int& width, int& height) { return impl_->gpu.read_display(width,height); }
uint64_t VulkanWindow::upload_texture(int width, int height, const void* rgba) {
    auto view = impl_->gpu.create_texture(width, height, rgba);
    if (!view) return 0;
    const auto descriptor = ImGui_ImplVulkan_AddTexture(view.sampler, view.view, view.layout);
    impl_->ui_textures.emplace(descriptor, view);
    return texture_id(descriptor);
}
void VulkanWindow::release_texture(uint64_t texture) {
    const auto descriptor = reinterpret_cast<VkDescriptorSet>(uintptr_t(texture));
    const auto it = impl_->ui_textures.find(descriptor);
    if (it == impl_->ui_textures.end()) return;
    ImGui_ImplVulkan_RemoveTexture(descriptor);
    impl_->gpu.destroy_texture(it->second);
    impl_->ui_textures.erase(it);
}
void VulkanWindow::new_frame() { ImGui_ImplVulkan_NewFrame(); }
void VulkanWindow::rebuild_fonts() { ImGui_ImplVulkan_DestroyFontsTexture(); ImGui_ImplVulkan_CreateFontsTexture(); }
void VulkanWindow::present(SDL_Window* window, ImDrawData* draw, bool vsync, bool capture) {
    impl_->render(window, draw, vsync, capture);
}
const std::vector<uint32_t>& VulkanWindow::captured_pixels(int& width, int& height) const {
    width = impl_->capture_width;
    height = impl_->capture_height;
    return impl_->capture_pixels;
}

} // namespace port

