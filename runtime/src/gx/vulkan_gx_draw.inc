// Graphics commands for native GX replay. Included in Replay::Impl so the
// Vulkan handles and their lifetimes stay inside the backend.
struct VertexParams {
    float viewport_scale[4], viewport_offset[4], efb_size[4];
    GpuXf xf;
    int32_t light_masks[4][4];
};
static_assert(offsetof(VertexParams, xf) == 48);
static_assert(offsetof(VertexParams, light_masks) == 48 + sizeof(GpuXf));
struct FragmentParams {
    int32_t reg[4][4], konst[4][4], aref[4];
    float st_scale[16][4];
    float alpha, pad, zrange[2];
    float fog[4];
    int32_t fog_color[4], ind_matrix[6][4];
    float tex_size[8][4], su[8][4];
};
static_assert(offsetof(FragmentParams, alpha) == 400 && offsetof(FragmentParams, fog) == 416);

void destroy(Buffer& buffer) {
    if (buffer.mapped) UnmapMemory(device, buffer.memory);
    if (buffer.handle) DestroyBuffer(device, buffer.handle, nullptr);
    if (buffer.memory) FreeMemory(device, buffer.memory, nullptr);
    buffer = {};
}

void buffer(Buffer& target, VkDeviceSize bytes, VkBufferUsageFlags usage) {
    const VkBufferCreateInfo info{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, nullptr, 0, bytes, usage};
    check(CreateBuffer(device, &info, nullptr, &target.handle), "vkCreateBuffer (draw)");
    VkMemoryRequirements req{};
    GetBufferMemoryRequirements(device, target.handle, &req);
    const VkMemoryAllocateInfo allocation{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, nullptr, req.size,
        memory_type(req.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT)};
    check(AllocateMemory(device, &allocation, nullptr, &target.memory), "vkAllocateMemory (draw)");
    check(BindBufferMemory(device, target.handle, target.memory, 0), "vkBindBufferMemory (draw)");
    void* data = nullptr;
    check(MapMemory(device, target.memory, 0, VK_WHOLE_SIZE, 0, &data), "vkMapMemory (upload)");
    target.mapped = static_cast<char*>(data);
}

void write(const Buffer& target, const void* data, VkDeviceSize size, VkDeviceSize offset = 0) {
    std::memcpy(target.mapped + offset, data, size_t(size));
}

struct UploadSlice { Buffer& buffer; VkDeviceSize offset; };

UploadSlice allocate_upload(VkDeviceSize bytes) {
    ++upload_copies;
    for (auto& staging : staging_buffers) {
        const auto offset = (staging.used + upload_alignment - 1) & ~(upload_alignment - 1);
        if (offset > staging.capacity || bytes > staging.capacity - offset) continue;
        staging.used = offset + bytes;
        return {staging.buffer, offset};
    }
    auto& staging = staging_buffers.emplace_back();
    staging.capacity = std::max<VkDeviceSize>(4 * 1024 * 1024, std::bit_ceil(bytes));
    buffer(staging.buffer, staging.capacity, VK_BUFFER_USAGE_TRANSFER_SRC_BIT);
    staging.used = bytes;
    ++upload_allocations;
    return {staging.buffer, 0};
}

void upload(Image& texture, unsigned w, unsigned h, const uint32_t* pixels,
            const std::vector<std::vector<uint32_t>>& mips = {}) {
    const auto levels = uint32_t(mips.size() + 1);
    create(texture, w, h, kColor, VK_IMAGE_ASPECT_COLOR_BIT,
           VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT, levels);
    std::vector<VkBufferImageCopy> regions;
    VkDeviceSize bytes = 0;
    for (unsigned level = 0; level < levels; ++level) {
        const unsigned width = std::max(1u, w >> level), height = std::max(1u, h >> level);
        const size_t count = size_t(width) * height;
        VkBufferImageCopy copy{};
        copy.bufferOffset = bytes;
        copy.imageSubresource = {texture.aspect, level, 0, 1};
        copy.imageExtent = {width, height, 1};
        regions.push_back(copy);
        if (level && mips[level-1].size() < count) throw std::runtime_error("Truncated GX mipmap");
        bytes += count * sizeof(uint32_t);
    }
    begin();
    const auto [staging, offset] = allocate_upload(bytes);
    for (unsigned level = 0; level < levels; ++level) {
        auto& copy = regions[level];
        copy.bufferOffset += offset;
        const auto* data = level ? mips[level - 1].data() : pixels;
        const auto size = VkDeviceSize(copy.imageExtent.width) * copy.imageExtent.height * sizeof(uint32_t);
        write(staging, data, size, copy.bufferOffset);
    }
    transition(texture, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
    CmdCopyBufferToImage(commands, staging.handle, texture.handle, texture.layout,
                         uint32_t(regions.size()), regions.data());
    transition(texture, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    if (!batching_frame) flush();
}

Image& texture_for(const Texture* source) {
    if (!source) return white;
    if (source->efb_copy >= 0) {
        const auto id = uint64_t(source->efb_copy);
        const auto found = copies.find(id);
        if (found == copies.end()) {
            if (!compiler.empty()) return white; // Match the OpenGL path before a referenced copy exists.
            throw std::runtime_error("Missing EFB texture copy " + std::to_string(id));
        }
        auto& raw = found->second.image;
        found->second.used = render_frame;
        if (source->copy_fmt == 6 && source->tex_fmt == 6) {
            if (raw.layout != VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL)
                transition(raw, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
            return raw;
        }
        auto& resident = converted[{id, source->tex_fmt, source->intensity}];
        resident.used = render_frame;
        if (!resident.image.handle) reinterpret_copy(raw, resident.image, *source);
        return resident.image;
    }
    auto& resident = uploaded[source->id];
    resident.used = render_frame;
    auto& image = resident.image;
    if (!image.handle) {
        if (source->w <= 0 || source->h <= 0 || source->rgba.size() < size_t(source->w) * source->h)
            throw std::runtime_error("Missing GX texture pixels");
        if (source->mips.size() >= std::bit_width(unsigned(std::max(source->w, source->h))))
            throw std::runtime_error("Too many GX mipmap levels");
        upload(image, source->w, source->h, source->rgba.data(), source->mips);
    }
    return image;
}

VkSampler sampler(unsigned min, bool linear, unsigned wrap_s, unsigned wrap_t, unsigned levels, int anisotropy_level = 1) {
    auto& cached = samplers[{min, linear, wrap_s, wrap_t, levels, anisotropy_level}];
    if (cached) return cached;
    const auto address = [](unsigned mode) {
        return mode == 1 ? VK_SAMPLER_ADDRESS_MODE_REPEAT :
               mode == 2 ? VK_SAMPLER_ADDRESS_MODE_MIRRORED_REPEAT : VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    };
    VkSamplerCreateInfo info{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
    info.magFilter = linear ? VK_FILTER_LINEAR : VK_FILTER_NEAREST;
    info.minFilter = min >= 3 ? VK_FILTER_LINEAR : VK_FILTER_NEAREST;
    info.mipmapMode = min == 2 || min == 6 ? VK_SAMPLER_MIPMAP_MODE_LINEAR : VK_SAMPLER_MIPMAP_MODE_NEAREST;
    const bool mipmapped = min == 1 || min == 2 || min == 5 || min == 6;
    info.maxLod = mipmapped ? float(levels - 1) : 0.f;
    info.anisotropyEnable = anisotropy_level > 1;
    info.maxAnisotropy = float(anisotropy_level);
    info.addressModeU = address(wrap_s);
    info.addressModeV = address(wrap_t);
    info.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    check(CreateSampler(device, &info, nullptr, &cached), "vkCreateSampler");
    return cached;
}

VkShaderModule shader_module(std::span<const uint32_t> words) {
    VkShaderModule module{};
    const VkShaderModuleCreateInfo info{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, nullptr, 0,
                                        words.size_bytes(), words.data()};
    check(CreateShaderModule(device, &info, nullptr, &module), "vkCreateShaderModule");
    return module;
}

VkShaderModule shader_module(const std::filesystem::path& path) {
    std::ifstream input(path, std::ios::binary | std::ios::ate);
    const std::streamoff size = input ? std::streamoff(input.tellg()) : 0;
    if (size < 20 || size > 1 << 20 || size % 4) throw std::runtime_error("Invalid GX SPIR-V: " + path.string());
    std::vector<uint32_t> words(size_t(size) / 4);
    input.seekg(0);
    if (!input.read(reinterpret_cast<char*>(words.data()), size) || words[0] != 0x07230203)
        throw std::runtime_error("Invalid GX SPIR-V: " + path.string());
    return shader_module(words);
}

std::wstring quote_argument(const std::filesystem::path& path) {
    // All paths here name files, so they cannot end in a backslash or contain quotes on Windows.
    return L"\"" + path.wstring() + L"\"";
}

VkShaderModule compile_shader(const std::string& source, std::string_view kind) {
    gc::Sha256 digest;
    digest.update(source.data(), source.size());
    const auto key = gc::Sha256::hex(digest.finish());
    if (const auto bundled = shader_library.find(key); bundled != shader_library.end())
        return shader_module(bundled->second);
    const auto base = shader_cache / (key + "." + std::string(kind));
    auto compiled = base;
    compiled += L".spv";
    if (std::filesystem::is_regular_file(compiled)) return shader_module(compiled);
    const auto compile_started = std::chrono::steady_clock::now();
    const auto temp = shader_cache / (key + "-" + std::to_string(GetCurrentProcessId()) + "." + std::string(kind));
    auto pending = temp;
    pending += L".spv";
    auto log = temp;
    log += L".log";
    struct Scratch {
        std::filesystem::path source, binary, log;
        ~Scratch() {
            std::error_code error;
            std::filesystem::remove(source, error);
            std::filesystem::remove(binary, error);
            std::filesystem::remove(log, error);
        }
    } scratch{temp,pending,log};
    {
        std::ofstream out(temp, std::ios::binary);
        out << source;
        if (!out) throw std::runtime_error("Cannot write the native Vulkan shader cache");
    }
    SECURITY_ATTRIBUTES inherit{sizeof(SECURITY_ATTRIBUTES), nullptr, TRUE};
    const HANDLE logfile = CreateFileW(log.c_str(), GENERIC_WRITE, FILE_SHARE_READ, &inherit, CREATE_ALWAYS,
                                       FILE_ATTRIBUTE_NORMAL, nullptr);
    if (logfile == INVALID_HANDLE_VALUE) throw std::runtime_error("Cannot open the native Vulkan shader log");
    const HANDLE input = CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, &inherit,
                                     OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (input == INVALID_HANDLE_VALUE) {
        CloseHandle(logfile);
        throw std::runtime_error("Cannot open the compiler input");
    }
    auto command = quote_argument(compiler) + L" -V --target-env vulkan1.3 -o " + quote_argument(pending) +
                   L" " + quote_argument(temp);
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    startup.dwFlags = STARTF_USESTDHANDLES;
    startup.hStdOutput = startup.hStdError = logfile;
    startup.hStdInput = input;
    PROCESS_INFORMATION process{};
    const BOOL created = CreateProcessW(compiler.c_str(), command.data(), nullptr, nullptr, TRUE,
                                         CREATE_NO_WINDOW, nullptr, shader_cache.c_str(), &startup, &process);
    CloseHandle(input);
    CloseHandle(logfile);
    if (!created) throw std::runtime_error("Cannot start the native Vulkan shader compiler");
    CloseHandle(process.hThread);
    const auto waited = WaitForSingleObject(process.hProcess, 20000);
    DWORD code = 1;
    if (waited == WAIT_OBJECT_0) GetExitCodeProcess(process.hProcess, &code);
    else {
        TerminateProcess(process.hProcess, 1);
        WaitForSingleObject(process.hProcess, 5000);
    }
    CloseHandle(process.hProcess);
    if (code != 0) {
        std::ifstream in(log, std::ios::binary);
        std::array<char, 2048> diagnostic{};
        in.read(diagnostic.data(), diagnostic.size() - 1);
        throw std::runtime_error("Cannot compile a GX shader for Vulkan: " + std::string(diagnostic.data()));
    }
    auto module = shader_module(pending);
    MoveFileExW(pending.c_str(), compiled.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH);
    if (std::getenv("SSNE_VULKAN_SHADER_TRACE")) {
        const auto elapsed = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - compile_started).count();
        std::fprintf(stderr, "[vulkan-shaders] compiled %s.%.*s in %.1f ms at GX frame %llu\n",
                     key.c_str(), int(kind.size()), kind.data(), elapsed, (unsigned long long)render_frame);
    }
    return module;
}

void initialize_draw_layouts(const std::filesystem::path& shader_directory) {
    constexpr VkDescriptorSetLayoutBinding bindings[] = {
        {0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 8, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
        {8, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC, 1, VK_SHADER_STAGE_VERTEX_BIT, nullptr},
        {9, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr}
    };
    const VkDescriptorSetLayoutCreateInfo layout_info{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, nullptr, 0,
                                                       uint32_t(std::size(bindings)), bindings};
    check(CreateDescriptorSetLayout(device, &layout_info, nullptr, &draw_layout), "vkCreateDescriptorSetLayout");
    const VkPipelineLayoutCreateInfo pipeline_info{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, nullptr, 0, 1, &draw_layout};
    check(CreatePipelineLayout(device, &pipeline_info, nullptr, &pipeline_layout), "vkCreatePipelineLayout");
    constexpr VkDescriptorSetLayoutBinding copy_sources[] = {
        {0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
        {1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr}
    };
    const VkDescriptorSetLayoutCreateInfo copy_info{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, nullptr, 0,
                                                     2, copy_sources};
    check(CreateDescriptorSetLayout(device, &copy_info, nullptr, &copy_layout), "vkCreateDescriptorSetLayout (GX copy)");
    constexpr VkPushConstantRange copy_format{VK_SHADER_STAGE_FRAGMENT_BIT, 0, 32};
    const VkPipelineLayoutCreateInfo copy_pipeline_info{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, nullptr, 0, 1,
                                                         &copy_layout, 1, &copy_format};
    check(CreatePipelineLayout(device, &copy_pipeline_info, nullptr, &copy_pipeline_layout), "vkCreatePipelineLayout (GX copy)");
    constexpr uint32_t opaque = 0xFFFFFFFFu;
    upload(white, 1, 1, &opaque);
    white_sampler = sampler(0, false, 0, 0, 1);
    if (compiler.empty()) {
        copy_vs = shader_module(shader_directory / "copy-format.vert.spv");
        copy_fs = shader_module(shader_directory / "copy-format.frag.spv");
        warp_fs = shader_module(shader_directory / "wide-angle.frag.spv");
    } else {
        const auto shaders = copy_reinterpret_shaders();
        copy_vs = compile_shader(shaders.vertex, "vert");
        copy_fs = compile_shader(shaders.fragment, "frag");
        warp_fs = compile_shader(wide_angle_fragment_shader(), "frag");
    }
}

VkDescriptorSet allocate_set(VkDescriptorSetLayout layout) {
    constexpr unsigned sets_per_pool = 256;
    if (descriptors_used == sets_per_pool) {
        descriptors_used = 0;
        ++descriptor_pool_index;
    }
    if (descriptor_pool_index == descriptor_pools.size()) {
        constexpr VkDescriptorPoolSize sizes[] = {
            {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 8 * sets_per_pool},
            {VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC, 2 * sets_per_pool}
        };
        const VkDescriptorPoolCreateInfo pool_info{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO, nullptr, 0,
            sets_per_pool, uint32_t(std::size(sizes)), sizes};
        auto& next = descriptor_pools.emplace_back();
        check(CreateDescriptorPool(device, &pool_info, nullptr, &next), "vkCreateDescriptorPool");
    }
    VkDescriptorSet set{};
    const VkDescriptorSetAllocateInfo alloc{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, nullptr,
                                            descriptor_pools[descriptor_pool_index], 1, &layout};
    check(AllocateDescriptorSets(device, &alloc, &set), "vkAllocateDescriptorSets");
    ++descriptors_used;
    return set;
}

VkDescriptorSet descriptors_for(const DrawTextures& textures) {
    auto& set = draw_sets[textures];
    if (set) return set;
    set = allocate_set(draw_layout);
    std::array<VkDescriptorImageInfo, 8> images{};
    for (size_t i = 0; i < images.size(); ++i)
        images[i] = {textures[i].sampler, textures[i].view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
    const VkDescriptorBufferInfo vertex{vertex_uniform_buffer.handle, 0, sizeof(VertexParams)};
    const VkDescriptorBufferInfo fragment{fragment_uniform_buffer.handle, 0, sizeof(FragmentParams)};
    const VkWriteDescriptorSet writes[] = {
        {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, set, 0, 0, uint32_t(images.size()),
            VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, images.data()},
        {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, set, 8, 0, 1,
            VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC, nullptr, &vertex},
        {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, set, 9, 0, 1,
            VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC, nullptr, &fragment}
    };
    UpdateDescriptorSets(device, uint32_t(std::size(writes)), writes, 0, nullptr);
    ++descriptor_writes;
    return set;
}

void prepare_draws(const GpuFrame& frame, const std::filesystem::path& shader_directory, size_t draw_count) {
    if (!draw_layout) initialize_draw_layouts(shader_directory);
    uniform_index = 0;
    if (draw_count > uniform_capacity) {
        const auto aligned = [this](size_t size) {
            return (size + uniform_alignment - 1) / uniform_alignment * uniform_alignment;
        };
        vertex_stride = aligned(sizeof(VertexParams));
        fragment_stride = aligned(sizeof(FragmentParams));
        uniform_capacity = std::bit_ceil(draw_count);
        destroy(vertex_uniform_buffer);
        destroy(fragment_uniform_buffer);
        buffer(vertex_uniform_buffer, uniform_capacity * vertex_stride, VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT);
        buffer(fragment_uniform_buffer, uniform_capacity * fragment_stride, VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT);
    }
    const auto geometry_buffer = [&](Buffer& target, VkDeviceSize& capacity, size_t size,
                                     VkBufferUsageFlags usage, const void* data) {
        if (!size) throw std::runtime_error("Empty geometry buffer in GX frame");
        if (size > capacity) {
            destroy(target);
            capacity = std::bit_ceil(size_t(size));
            buffer(target, capacity, usage);
        }
        write(target, data, size);
    };
    geometry_buffer(vertex_buffer, vertex_capacity, frame.vtx.size(), VK_BUFFER_USAGE_VERTEX_BUFFER_BIT, frame.vtx.data());
    geometry_buffer(index_buffer, index_capacity, frame.idx.size() * sizeof(uint32_t),
                    VK_BUFFER_USAGE_INDEX_BUFFER_BIT, frame.idx.data());
}

void destroy_draw_resources() {
    for (const auto& [key, pipeline] : pipelines) if (pipeline) DestroyPipeline(device, pipeline, nullptr);
    pipelines.clear();
    for (const auto& [key, pipeline] : copy_pipelines) if (pipeline) DestroyPipeline(device, pipeline, nullptr);
    copy_pipelines.clear();
    if (fxaa_fs) DestroyShaderModule(device, std::exchange(fxaa_fs, {}), nullptr);
    shader_ids.clear();
    shader_keys.clear();
    vertex_capacity = index_capacity = 0;
    uniform_capacity = 0;
    white_sampler = {};
    draw_sets.clear();
    if (copy_vs) DestroyShaderModule(device, std::exchange(copy_vs, {}), nullptr);
    if (copy_fs) DestroyShaderModule(device, std::exchange(copy_fs, {}), nullptr);
    if (warp_fs) DestroyShaderModule(device, std::exchange(warp_fs, {}), nullptr);
    for (const auto& [vertex, fragment] : shader_modules) {
        if (vertex) DestroyShaderModule(device, vertex, nullptr);
        if (fragment) DestroyShaderModule(device, fragment, nullptr);
    }
    shader_modules.clear();
    for (auto descriptor_pool : descriptor_pools)
        if (descriptor_pool) DestroyDescriptorPool(device, descriptor_pool, nullptr);
    descriptor_pools.clear();
    if (pipeline_layout) DestroyPipelineLayout(device, std::exchange(pipeline_layout, {}), nullptr);
    if (copy_pipeline_layout) DestroyPipelineLayout(device, std::exchange(copy_pipeline_layout, {}), nullptr);
    if (copy_layout) DestroyDescriptorSetLayout(device, std::exchange(copy_layout, {}), nullptr);
    if (draw_layout) DestroyDescriptorSetLayout(device, std::exchange(draw_layout, {}), nullptr);
    for (const auto& [key, value] : samplers) if (value) DestroySampler(device, value, nullptr);
    samplers.clear();
    for (auto& [key, item] : uploaded) destroy(item.image);
    uploaded.clear();
    for (auto& [key, item] : converted) destroy(item.image);
    converted.clear();
    destroy(white);
    destroy(vertex_buffer);
    destroy(index_buffer);
    destroy(vertex_uniform_buffer);
    destroy(fragment_uniform_buffer);
}

VkPipeline copy_pipeline(unsigned mask) {
    const auto sample_count = mask >= 1 && mask <= 3 ? applied_samples : VK_SAMPLE_COUNT_1_BIT;
    auto& pipeline = copy_pipelines[{mask, sample_count}];
    if (pipeline) return pipeline;
    const bool warping = mask == 3;
    const VkPipelineShaderStageCreateInfo stages[] = {
        {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_VERTEX_BIT, copy_vs, "main"},
        {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_FRAGMENT_BIT, mask == 4 ? fxaa_fs : warping ? warp_fs : copy_fs, "main"}
    };
    const VkPipelineVertexInputStateCreateInfo inputs{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
    const VkPipelineInputAssemblyStateCreateInfo assembly{VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO,
        nullptr, 0, VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST};
    const VkPipelineViewportStateCreateInfo viewport{VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO,
        nullptr, 0, 1, nullptr, 1, nullptr};
    VkPipelineRasterizationStateCreateInfo raster{VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
    raster.polygonMode = VK_POLYGON_MODE_FILL;
    raster.lineWidth = 1.f;
    const VkPipelineMultisampleStateCreateInfo samples{VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO,
        nullptr, 0, sample_count};
    VkPipelineColorBlendAttachmentState color_state{};
    color_state.colorWriteMask = mask == 2 ? VK_COLOR_COMPONENT_A_BIT : VkColorComponentFlags(7);
    if (mask == 0 || mask == 4 || warping) color_state.colorWriteMask |= VK_COLOR_COMPONENT_A_BIT;
    VkPipelineColorBlendStateCreateInfo blend{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
    blend.attachmentCount = 1;
    blend.pAttachments = &color_state;
    constexpr VkDynamicState states[] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
    const VkPipelineDynamicStateCreateInfo dynamic{VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO,
        nullptr, 0, 2, states};
    VkPipelineDepthStencilStateCreateInfo depth_state{VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO};
    depth_state.depthTestEnable = depth_state.depthWriteEnable = warping;
    depth_state.depthCompareOp = VK_COMPARE_OP_ALWAYS;
    const VkPipelineRenderingCreateInfo format{VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO,
        nullptr, 0, 1, &kColor, warping ? kDepth : VK_FORMAT_UNDEFINED};
    VkGraphicsPipelineCreateInfo info{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
    info.pNext = &format;
    info.stageCount = 2;
    info.pStages = stages;
    info.pVertexInputState = &inputs;
    info.pInputAssemblyState = &assembly;
    info.pViewportState = &viewport;
    info.pRasterizationState = &raster;
    info.pMultisampleState = &samples;
    info.pColorBlendState = &blend;
    info.pDepthStencilState = warping ? &depth_state : nullptr;
    info.pDynamicState = &dynamic;
    info.layout = copy_pipeline_layout;
    check(CreateGraphicsPipelines(device, pipeline_cache, 1, &info, nullptr, &pipeline), "vkCreateGraphicsPipelines (GX copy)");
    pipeline_cache_changed = true;
    return pipeline;
}

void texture_pass(Image& raw, Image& target, VkRect2D rect, unsigned mask, const void* constants,
                  uint32_t size, Image* sample_depth = nullptr) {
    const auto pipeline = copy_pipeline(mask);
    const auto set = allocate_set(copy_layout);
    const bool linear = sample_depth || mask == 4;
    const VkDescriptorImageInfo image{sampler(linear ? 4 : 0, linear, 0, 0, 1), raw.view,
                                      VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
    const VkDescriptorImageInfo depth_image{sampler(0, false, 0, 0, 1), sample_depth ? sample_depth->view : white.view,
                                            VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
    const VkWriteDescriptorSet writes[] = {
        {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, set, 0, 0, 1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, &image},
        {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, set, 1, 0, 1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, &depth_image}
    };
    UpdateDescriptorSets(device, 2, writes, 0, nullptr);

    transition(raw, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    const bool overwrite = mask == 0 || mask == 4;
    const auto color = render_attachment(target, overwrite ? VK_ATTACHMENT_LOAD_OP_DONT_CARE : VK_ATTACHMENT_LOAD_OP_LOAD);
    VkRenderingAttachmentInfo depth_target{};
    if (sample_depth) {
        transition(*sample_depth, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
        depth_target = render_attachment(depth, VK_ATTACHMENT_LOAD_OP_LOAD);
    }
    VkRenderingInfo rendering{VK_STRUCTURE_TYPE_RENDERING_INFO};
    rendering.renderArea = rect;
    rendering.layerCount = 1;
    rendering.colorAttachmentCount = 1;
    rendering.pColorAttachments = &color;
    if (sample_depth) rendering.pDepthAttachment = &depth_target;
    CmdBeginRendering(commands, &rendering);
    const VkViewport viewport{float(rect.offset.x),float(rect.offset.y),float(rect.extent.width),float(rect.extent.height),0,1};
    CmdSetViewport(commands, 0, 1, &viewport);
    CmdSetScissor(commands, 0, 1, &rect);
    CmdBindPipeline(commands, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
    CmdBindDescriptorSets(commands, VK_PIPELINE_BIND_POINT_GRAPHICS, copy_pipeline_layout, 0, 1, &set, 0, nullptr);
    if (size) CmdPushConstants(commands, copy_pipeline_layout, VK_SHADER_STAGE_FRAGMENT_BIT, 0, size, constants);
    CmdDraw(commands, 3, 1, 0, 0);
    CmdEndRendering(commands);
    if (overwrite) transition(target, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
}

void reinterpret_copy(Image& raw, Image& target, const Texture& texture) {
    acquire_copy(target, raw.extent.width, raw.extent.height, true);
    const int32_t mode[4]{texture.copy_fmt, texture.tex_fmt, texture.intensity ? 1 : 0, 0};
    texture_pass(raw, target, {{0, 0}, raw.extent}, 0, mode, sizeof(mode));
}

void masked_clear(const GpuCmd& c) {
    if (!draw_layout) throw std::runtime_error("A masked GX clear needs the copy shaders");
    const int x0 = std::clamp(c.x, 0, EFB_W), y0 = std::clamp(c.y, 0, EFB_H);
    const int x1 = int(std::clamp(int64_t(c.x) + c.w, int64_t(0), int64_t(EFB_W)));
    const int y1 = int(std::clamp(int64_t(c.y) + c.h, int64_t(0), int64_t(EFB_H)));
    if (x1 <= x0 || y1 <= y0) return;
    const int32_t mode[4]{-1, std::bit_cast<int32_t>(c.color), 0, 0};
    texture_pass(white, efb, {{sx(x0),sy(y0)},{uint32_t(sx(x1)-sx(x0)),uint32_t(sy(y1)-sy(y0))}}, c.cu ? 1 : 2, mode, sizeof(mode));
}

WideAngleProjection apply_wide_angle(const GpuCmd& c, const GpuFrame& frame) {
    if (c.x < 0 || c.y < 0 || c.w < 2 || c.h < 2 ||
        c.x > EFB_W || c.y > EFB_H || c.w > EFB_W-c.x || c.h > EFB_H-c.y) return {};
    float tan_half_x = c.wide_angle_tan_half_x;
    if (player_views && frame.local_camera) {
        tan_half_x *= frame.wide;
        if (fov > 0) tan_half_x *= std::tan(fov * .00872664626f) / std::tan(63.f * .00872664626f);
    }
    const auto projection = WideAngleProjection::make(tan_half_x, c.wide_angle_strength);
    if (projection.distance == 0.f) return {};
    const int x = sx(c.x), y = sy(c.y);
    const auto w = uint32_t(sx(c.x+c.w) - x), h = uint32_t(sy(c.y+c.h) - y);
    if (!warp_color.handle || warp_color.extent.width != w || warp_color.extent.height != h) {
        retire(warp_color);
        retire(warp_depth);
        create(warp_color,w,h,kColor,VK_IMAGE_ASPECT_COLOR_BIT,VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT);
        create(warp_depth,w,h,kDepth,VK_IMAGE_ASPECT_DEPTH_BIT,VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT);
    }
    const VkOffset3D source[]{{x,y,0},{x+int(w),y+int(h),1}};
    const VkOffset3D dest[]{{0,0,0},{int(w),int(h),1}};
    copy_color(warp_color,source,dest,VK_FILTER_NEAREST);
    auto& source_depth = depth_for_copy({{x,y},{w,h}});
    transition(source_depth, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
    transition(warp_depth, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
    VkImageCopy region{};
    region.srcSubresource = region.dstSubresource = {VK_IMAGE_ASPECT_DEPTH_BIT,0,0,1};
    region.srcOffset = {x,y,0};
    region.extent = {w,h,1};
    CmdCopyImage(commands,source_depth.handle,source_depth.layout,warp_depth.handle,warp_depth.layout,1,&region);
    const float constants[8]{float(x),float(y),float(w),float(h), projection.tan_half_horizontal,projection.distance,0,0};
    texture_pass(warp_color,efb,{{x,y},{w,h}},3,constants,sizeof(constants),&warp_depth);
    return projection;
}

static VkBlendFactor blend_factor(unsigned f, bool src, bool dst_alpha) {
    switch (f) {
        case 0: return VK_BLEND_FACTOR_ZERO;
        case 1: return VK_BLEND_FACTOR_ONE;
        case 2: return src ? VK_BLEND_FACTOR_DST_COLOR : VK_BLEND_FACTOR_SRC_COLOR;
        case 3: return src ? VK_BLEND_FACTOR_ONE_MINUS_DST_COLOR : VK_BLEND_FACTOR_ONE_MINUS_SRC_COLOR;
        case 4: return VK_BLEND_FACTOR_SRC1_ALPHA;
        case 5: return VK_BLEND_FACTOR_ONE_MINUS_SRC1_ALPHA;
        case 6: return dst_alpha ? VK_BLEND_FACTOR_DST_ALPHA : VK_BLEND_FACTOR_ONE;
        default: return dst_alpha ? VK_BLEND_FACTOR_ONE_MINUS_DST_ALPHA : VK_BLEND_FACTOR_ZERO;
    }
}

VkPipeline pipeline(unsigned id, const GpuCmd& c, const GpuState& state) {
    const auto& cfg = state.cfg;
    const uint32_t mode = cfg.blend;
    const bool mirror = state.vp[0] < 0.f;
    auto& result = pipelines[{id, c.stride, mode, (state.cull << 3) | cfg.z_func, mirror,
                              cfg.z_enable, cfg.z_update, cfg.dst_has_alpha, cfg.const_alpha_en, applied_samples}];
    if (result) return result;
    const auto& [vs, fs] = shader_modules.at(id);
    const VkPipelineShaderStageCreateInfo stages[] = {
        {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_VERTEX_BIT, vs, "main"},
        {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_FRAGMENT_BIT, fs, "main"}
    };
    const VkVertexInputBindingDescription binding{0, c.stride, VK_VERTEX_INPUT_RATE_VERTEX};
    std::array<VkVertexInputAttributeDescription, 15> attributes{{{0,0,VK_FORMAT_R32G32B32A32_SFLOAT,0},
        {1,0,VK_FORMAT_R8G8B8A8_UNORM,16},{2,0,VK_FORMAT_R8G8B8A8_UNORM,20}}};
    unsigned attribute_count = 3;
    if (state.vcfg.mode) {
        const auto layout = gpu_vtx_layout(state.vcfg.attrs);
        const auto insert = [&](unsigned location, int offset, VkFormat format) {
            if (offset >= 0) attributes[attribute_count++] = {location, 0, format, unsigned(offset)};
        };
        insert(3, layout.vpos, VK_FORMAT_R32G32B32_SFLOAT);
        insert(4, layout.vnrm, VK_FORMAT_R32G32B32_SFLOAT);
        insert(5, layout.rpos, VK_FORMAT_R32G32B32_SFLOAT);
        insert(6, layout.rnrm, VK_FORMAT_R32G32B32_SFLOAT);
        for (unsigned i = 0; i < 8; ++i) insert(7 + i, layout.tc[i], VK_FORMAT_R32G32_SFLOAT);
    } else {
        for (unsigned i = 0; i < c.ntex; ++i)
            attributes[attribute_count++] = {3+i, 0, VK_FORMAT_R32G32B32_SFLOAT, 24+12*i};
    }
    const VkPipelineVertexInputStateCreateInfo inputs{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO, nullptr, 0,
        1, &binding, attribute_count, attributes.data()};
    const VkPipelineInputAssemblyStateCreateInfo assembly{VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO,
        nullptr, 0, VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST};
    const VkPipelineViewportStateCreateInfo view{VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO, nullptr, 0, 1, nullptr, 1, nullptr};
    VkPipelineRasterizationStateCreateInfo raster{VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
    raster.depthClampEnable = VK_TRUE;
    raster.polygonMode = VK_POLYGON_MODE_FILL;
    raster.cullMode = state.cull == 1 ? VK_CULL_MODE_BACK_BIT : state.cull == 2 ? VK_CULL_MODE_FRONT_BIT : VK_CULL_MODE_NONE;
    raster.frontFace = mirror ? VK_FRONT_FACE_COUNTER_CLOCKWISE : VK_FRONT_FACE_CLOCKWISE;
    raster.lineWidth = 1.f;
    const VkPipelineMultisampleStateCreateInfo sample{VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO,
        nullptr, 0, applied_samples};
    VkPipelineDepthStencilStateCreateInfo depth_state{VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO};
    depth_state.depthTestEnable = cfg.z_enable;
    depth_state.depthWriteEnable = cfg.z_enable && cfg.z_update;
    depth_state.depthCompareOp = VkCompareOp(cfg.z_func);
    VkPipelineColorBlendAttachmentState target{};
    target.blendEnable = (mode & 1u) != 0;
    const bool subtract = (mode & (1u << 11)) != 0;
    const auto op = subtract ? VK_BLEND_OP_REVERSE_SUBTRACT : VK_BLEND_OP_ADD;
    target.srcColorBlendFactor = subtract ? VK_BLEND_FACTOR_ONE : blend_factor((mode >> 8) & 7, true, cfg.dst_has_alpha);
    target.dstColorBlendFactor = subtract ? VK_BLEND_FACTOR_ONE : blend_factor((mode >> 5) & 7, false, cfg.dst_has_alpha);
    target.colorBlendOp = op;
    target.srcAlphaBlendFactor = cfg.const_alpha_en ? VK_BLEND_FACTOR_ONE : target.srcColorBlendFactor;
    target.dstAlphaBlendFactor = cfg.const_alpha_en ? VK_BLEND_FACTOR_ZERO : target.dstColorBlendFactor;
    target.alphaBlendOp = cfg.const_alpha_en ? VK_BLEND_OP_ADD : op;
    target.colorWriteMask = mode & (1u << 3) ? VkColorComponentFlags(7) : 0u;
    if ((mode & (1u << 4)) && cfg.dst_has_alpha) target.colorWriteMask |= VK_COLOR_COMPONENT_A_BIT;
    VkPipelineColorBlendStateCreateInfo blend{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
    blend.logicOpEnable = (mode & 3u) == 2u;
    blend.logicOp = VkLogicOp((mode >> 12) & 15);
    blend.attachmentCount = 1;
    blend.pAttachments = &target;
    constexpr VkDynamicState dynamic_states[] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
    const VkPipelineDynamicStateCreateInfo dynamic{VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO, nullptr, 0, 2, dynamic_states};
    const VkPipelineRenderingCreateInfo formats{VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO, nullptr, 0, 1, &kColor, kDepth};
    VkGraphicsPipelineCreateInfo info{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
    info.pNext = &formats;
    info.stageCount = 2;
    info.pStages = stages;
    info.pVertexInputState = &inputs;
    info.pInputAssemblyState = &assembly;
    info.pViewportState = &view;
    info.pRasterizationState = &raster;
    info.pMultisampleState = &sample;
    info.pDepthStencilState = &depth_state;
    info.pColorBlendState = &blend;
    info.pDynamicState = &dynamic;
    info.layout = pipeline_layout;
    const auto started = std::chrono::steady_clock::now();
    check(CreateGraphicsPipelines(device, pipeline_cache, 1, &info, nullptr, &result), "vkCreateGraphicsPipelines");
    pipeline_cache_changed = true;
    if (std::getenv("SSNE_VULKAN_SHADER_TRACE")) {
        const auto elapsed = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count();
        if (elapsed >= 4.)
            std::fprintf(stderr, "[vulkan-shaders] driver built pipeline in %.1f ms at GX frame %llu\n",
                         elapsed, (unsigned long long)render_frame);
    }
    return result;
}

void draw(const GpuFrame& frame, const GpuCmd& c, unsigned shader, int panorama = hd_sky::a114_stock) {
    const auto& state = frame.states.at(c.state);
    const auto& cfg = state.cfg;
    const auto stride = state.vcfg.mode == 1 ? gpu_vtx_layout(state.vcfg.attrs).stride : 24 + 12 * c.ntex;
    if (state.vcfg.mode > 1 || c.ntex > 8 || state.vcfg.ntg > 8 || c.stride != stride)
        throw std::runtime_error("Invalid GX vertex layout in capture");
    if (c.idx_first > frame.idx.size() || c.idx_count > frame.idx.size() - c.idx_first ||
        c.vtx_off + uint64_t(c.stride) * c.vcount > frame.vtx.size())
        throw std::runtime_error("Invalid draw buffer bounds in GX capture");
    for (size_t i = c.idx_first; i < c.idx_first + c.idx_count; ++i)
        if (frame.idx[i] >= c.vcount) throw std::runtime_error("Invalid vertex index in GX capture");
    auto x0 = std::clamp(cfg.scissor_x0, 0, EFB_W);
    auto x1 = std::clamp(cfg.scissor_x1, -1, EFB_W - 1);
    if (state.vp[0] < 0.f) reflect_world_scissor(state.vp[3] - 342.f - cfg.xoff, x0, x1);
    const auto y0 = std::clamp(cfg.scissor_y0, 0, EFB_H);
    const auto y1 = std::clamp(cfg.scissor_y1, -1, EFB_H - 1);
    if (x1 < x0 || y1 < y0 || state.cull == 3 || !c.idx_count) return;

    VertexParams vertex{{state.vp[0], state.vp[1], state.vp[2], 0},
        {state.vp[3] - 342.f - cfg.xoff, state.vp[4] - 342.f - cfg.yoff, state.vp[5], 0},
        {float(EFB_W), float(EFB_H), 0, 0}, {}, {}};
    if (state.vcfg.mode) {
        vertex.xf = state.xf;
        for (unsigned channel = 0; channel < 2; ++channel)
            for (unsigned part = 0; part < 2; ++part)
                vertex.light_masks[2*channel + part][0] = int32_t(state.vcfg.lp[channel][part] >> 8);
    }
    const bool local_camera = player_views && frame.local_camera;
    if (local_camera && state.perspective && !state.local_ui && !state.canvas_fitted) {
        vertex.viewport_scale[0] /= frame.wide;
        if (state.vp[5] >= .2f * 16777216.f && fov > 0.f) {
            const float zoom = std::tan(63.f * .00872664626f) / std::tan(fov * .00872664626f);
            vertex.viewport_scale[0] *= zoom;
            vertex.viewport_scale[1] *= zoom;
        }
    }
    if (!state.canvas_fitted && local_camera && state.local_ui && !full_view_overlay(frame, c))
        vertex.viewport_scale[0] /= frame.wide;
    if (state.perspective && (state.local_ui || state.canvas_fitted)) {
        if (!local_camera && !state.canvas_fitted) vertex.viewport_scale[0] /= frame.wide;
        vertex.viewport_offset[0] = EFB_W*.5f + (vertex.viewport_offset[0] - EFB_W*.5f) / frame.wide;
    }

    FragmentParams fragment{};
    for (unsigned i = 0; i < 4; ++i)
        for (unsigned j = 0; j < 4; ++j) {
            fragment.reg[i][j] = cfg.tev_reg[i][j];
            fragment.konst[i][j] = cfg.konst[i][j];
        }
    fragment.aref[0] = int32_t(cfg.alpha_cmp & 255u);
    fragment.aref[1] = int32_t((cfg.alpha_cmp >> 8) & 255u);
    fragment.alpha = float(cfg.const_alpha) / 255.f;
    const auto depth_plane = [](double z) { return float(std::round(std::clamp(z / 16777216.0, 0.0, 1.0)*16777215.0)/16777215.0); };
    fragment.zrange[0] = depth_plane(double(state.vp[5]) - state.vp[2]);
    fragment.zrange[1] = depth_plane(state.vp[5]);
    fragment.fog[0] = cfg.fog_a;
    fragment.fog[1] = cfg.fog_c;
    fragment.fog[2] = float(cfg.fog_bmag);
    fragment.fog[3] = float(cfg.fog_bshift);
    for (unsigned i = 0; i < 3; ++i) {
        fragment.fog_color[i] = cfg.fog_color[i];
        for (unsigned j = 0; j < 3; ++j) {
            fragment.ind_matrix[2*i][j] = cfg.ind_mtx[i][2*j];
            fragment.ind_matrix[2*i+1][j] = cfg.ind_mtx[i][2*j+1];
        }
        fragment.ind_matrix[2*i][3] = cfg.ind_shift[i];
    }

    std::array<bool, 8> used{};
    for (int i = 0; i < cfg.stages; ++i)
        if (cfg.st[i].tex_enabled) used.at(cfg.st[i].texmap) = true;
    for (int i = 0; i < cfg.nind; ++i) used.at(cfg.ind_map[i]) = true;
    DrawTextures textures{};
    for (size_t i = 0; i < textures.size(); ++i) {
        const auto* t = cfg.tex[i];
        if (used[i] && t) {
            unsigned levels = 0;
            const bool inherited = i == 0 && panorama >= 0 && panorama < hd_sky::a114_signed_floor;
            const bool stock_floor = i == 0 && panorama == hd_sky::a114_signed_floor;
            auto* replacement = inherited ? a114_sky_images[panorama]
                              : stock_floor ? nullptr : hd_texture_for(t, state, levels);
            auto& image = replacement ? *replacement : texture_for(t);
            if (!replacement) levels = image.levels;
            if (inherited) levels = 1;
            const auto min = inherited ? 4u : cfg.min_filter[i];
            const auto linear = cfg.linear[i];
            const int a94_face = i == 0 && a94_sky_active && replacement ? a94_face_for(t) : -1;
            const bool a94_normalize = a94_face >= 0 && hd_sky::a94_sky_context(c, state, true) &&
                hd_sky::a94_negative_sky_uv(hd_sky::a9_sky_bounds(frame, c, state.vcfg, state.xf));
            const bool clamp_sky = inherited || a94_normalize;
            if (clamp_sky) hd_sky::a94_sky_normalize(state.vcfg, vertex.xf);
            const bool anisotropic_surface = t->efb_copy < 0 && levels > 1 && linear && (min == 5 || min == 6);
            textures[i] = {sampler(min,linear,clamp_sky ? 0 : cfg.wrap_s[i],clamp_sky ? 0 : cfg.wrap_t[i],levels,
                                   anisotropic_surface ? anisotropy : 1), image.view};
            static const bool trace_sky = std::getenv("SSNE_TEST_HIDDEN") && std::getenv("SSNE_HD_TEST_MATCH_LOG");
            if (trace_sky && a94_normalize && !(a94_observed & (1u << a94_face))) {
                a94_observed |= 1u << a94_face;
                std::fprintf(stderr, "[vulkan-hd-sky-a94] corrected %s\n", hd::a9_sky_face_keys[a94_face]);
            }
            if (trace_sky && (inherited || stock_floor) && !(a114_observed & (1u << panorama))) {
                a114_observed |= 1u << panorama;
                if (stock_floor) std::fprintf(stderr, "[vulkan-hd-sky-a114] stock floor y=106\n");
                else {
                    const auto& face = hd_sky::a114_sky_faces[panorama];
                    std::fprintf(stderr, "[vulkan-hd-sky-a114] draw %s inherited %s\n", face.plane, face.key.data());
                }
            }
        } else {
            textures[i] = {white_sampler, white.view};
        }
        fragment.tex_size[i][0] = t ? float(std::max(t->w, 1)) : 1.f;
        fragment.tex_size[i][1] = t ? float(std::max(t->h, 1)) : 1.f;
        fragment.su[i][0] = cfg.su_s[i];
        fragment.su[i][1] = cfg.su_t[i];
    }
    for (int i = 0; i < cfg.stages; ++i) {
        const auto& st = cfg.st[i];
        fragment.st_scale[i][0] = cfg.su_s[st.texcoord & 7] / fragment.tex_size[st.texmap & 7][0];
        fragment.st_scale[i][1] = cfg.su_t[st.texcoord & 7] / fragment.tex_size[st.texmap & 7][1];
    }
    const VkDeviceSize vertex_offset = uniform_index * vertex_stride;
    const VkDeviceSize fragment_offset = uniform_index * fragment_stride;
    ++uniform_index;
    if (vertex_offset > UINT32_MAX || fragment_offset > UINT32_MAX)
        throw std::runtime_error("GX frame exceeds the Vulkan dynamic uniform offset range");
    write(vertex_uniform_buffer, &vertex, sizeof(vertex), vertex_offset);
    write(fragment_uniform_buffer, &fragment, sizeof(fragment), fragment_offset);

    const auto set = descriptors_for(textures);
    const auto pipeline_handle = pipeline(shader, c, state);
    begin_efb_rendering();
    if (!bound_draw_pipeline) {
        const VkViewport viewport{0,0,float(efb.extent.width),float(efb.extent.height),0,1};
        CmdSetViewport(commands,0,1,&viewport);
        CmdBindIndexBuffer(commands,index_buffer.handle,0,VK_INDEX_TYPE_UINT32);
    }
    int scissor_left = sx(x0), scissor_right = sx(x1 + 1);
    if ((state.canvas_fitted || (state.local_ui && !local_camera)) && frame.wide > 1.001f && (x0 > 0 || x1 < EFB_W - 1)) {
        const double offset = double(EFB_W) * .5 * (double(frame.wide) - 1.);
        scissor_left = std::clamp(int(std::lround((x0 + offset) * raster_scale())), 0, sx(EFB_W));
        scissor_right = std::clamp(int(std::lround((x1 + 1 + offset) * raster_scale())), 0, sx(EFB_W));
    }
    const VkRect2D scissor{{scissor_left,sy(y0)},{uint32_t(scissor_right-scissor_left),uint32_t(sy(y1+1)-sy(y0))}};
    if (!draw_scissor_valid || draw_scissor.offset.x != scissor.offset.x ||
        draw_scissor.offset.y != scissor.offset.y || draw_scissor.extent.width != scissor.extent.width ||
        draw_scissor.extent.height != scissor.extent.height) {
        CmdSetScissor(commands,0,1,&scissor);
        draw_scissor = scissor;
        draw_scissor_valid = true;
    }
    if (bound_draw_pipeline != pipeline_handle) {
        CmdBindPipeline(commands, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline_handle);
        bound_draw_pipeline = pipeline_handle;
    }
    const uint32_t uniform_offsets[] = {uint32_t(vertex_offset), uint32_t(fragment_offset)};
    CmdBindDescriptorSets(commands,VK_PIPELINE_BIND_POINT_GRAPHICS,pipeline_layout,0,1,&set,2,uniform_offsets);
    const VkDeviceSize offset = c.vtx_off;
    CmdBindVertexBuffers(commands,0,1,&vertex_buffer.handle,&offset);
    CmdDrawIndexed(commands,c.idx_count,1,c.idx_first,0,0);
    ++recorded_draws;
}

