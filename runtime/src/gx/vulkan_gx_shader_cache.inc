void load_shader_library(const std::filesystem::path& path) {
    std::ifstream input(path, std::ios::binary | std::ios::ate);
    if (!input) return;
    constexpr std::streamoff max_bytes = 128ll * 1024 * 1024;
    if (input.tellg() < 12 || input.tellg() > max_bytes) return;
    input.seekg(0);
    std::array<char, 8> version{};
    uint32_t count = 0;
    if (!input.read(version.data(), version.size()) || std::string_view(version.data(), version.size()) != "SGVKSPV1" ||
        !input.read(reinterpret_cast<char*>(&count), sizeof(count)) || count > 10000)
        return;
    decltype(shader_library) stages;
    stages.reserve(count);
    for (uint32_t i = 0; i < count; ++i) {
        std::string key(64, '\0');
        uint32_t size = 0;
        if (!input.read(key.data(), key.size()) || key.find_first_not_of("0123456789abcdef") != std::string::npos ||
            !input.read(reinterpret_cast<char*>(&size), sizeof(size)) || size < 20 || size > 1u << 20 || size % 4)
            return;
        std::vector<uint32_t> words(size / sizeof(uint32_t));
        if (!input.read(reinterpret_cast<char*>(words.data()), size) || words.front() != 0x07230203 ||
            !stages.emplace(std::move(key), std::move(words)).second)
            return;
    }
    if (input.peek() != std::char_traits<char>::eof()) return;
    shader_library = std::move(stages);
    std::fprintf(stderr, "[vulkan] %zu precompiled GX shader stages available\n", shader_library.size());
}

static std::vector<char> read_pipeline_cache(const std::filesystem::path& path,
                                             const VkPhysicalDeviceProperties& properties,
                                             bool packaged) {
    std::ifstream stored(path, std::ios::binary | std::ios::ate);
    if (!stored) return {};
    constexpr std::streamoff limit = 32u * 1024 * 1024;
    const auto size = std::streamoff(stored.tellg()) - (packaged ? 64 : 0);
    VkPipelineCacheHeaderVersionOne header{};
    if (size < std::streamoff(sizeof(header)) || size > limit) return {};
    stored.seekg(0);
    if (!stored.read(reinterpret_cast<char*>(&header), sizeof(header)) ||
        header.headerSize != sizeof(header) || header.headerVersion != VK_PIPELINE_CACHE_HEADER_VERSION_ONE ||
        header.vendorID != properties.vendorID || header.deviceID != properties.deviceID ||
        std::memcmp(header.pipelineCacheUUID, properties.pipelineCacheUUID, VK_UUID_SIZE))
        return {};
    std::vector<char> binary(static_cast<size_t>(size));
    std::memcpy(binary.data(), &header, sizeof(header));
    if (!stored.read(binary.data() + sizeof(header), size - sizeof(header))) return {};
    if (packaged) {
        // A local seed is a complete vkGetPipelineCacheData blob followed by
        // its SHA-256 in hex. Never pass the checksum or damaged data to Vulkan.
        std::string expected(64, '\0');
        gc::Sha256 digest;
        digest.update(binary.data(), binary.size());
        if (!stored.read(expected.data(), expected.size()) ||
            gc::Sha256::hex(digest.finish()) != expected) return {};
    }
    return binary;
}

void open_pipeline_cache(const VkPhysicalDeviceProperties& properties) {
    auto binary = read_pipeline_cache(shader_cache / "pipeline-cache.bin", properties, false);
    // Never replace a compatible profile cache. Seeds are optional and read-only.
    const bool fresh = binary.empty();
    if (fresh && !compiler.empty())
        binary = read_pipeline_cache(compiler.parent_path() / "gx-pipelines.seed", properties, true);
    VkPipelineCacheCreateInfo info{VK_STRUCTURE_TYPE_PIPELINE_CACHE_CREATE_INFO};
    info.initialDataSize = binary.size();
    info.pInitialData = binary.empty() ? nullptr : binary.data();
    if (CreatePipelineCache(device, &info, nullptr, &pipeline_cache) != VK_SUCCESS) {
        pipeline_cache = {};
        if (!binary.empty()) {
            binary.clear();
            info.initialDataSize = 0;
            info.pInitialData = nullptr;
            if (CreatePipelineCache(device, &info, nullptr, &pipeline_cache) != VK_SUCCESS)
                pipeline_cache = {};
        }
    }
    if (pipeline_cache && fresh && !binary.empty())
        std::fprintf(stderr, "[vulkan] initialized from compatible local pipeline seed\n");
    if (pipeline_cache) std::fprintf(stderr, "[vulkan] driver pipeline cache loaded (%zu bytes)\n", binary.size());
}

void save_pipeline_cache() noexcept {
    try {
        if (!pipeline_cache || !pipeline_cache_changed || shader_cache.empty()) return;
        size_t size = 0;
        if (GetPipelineCacheData(device, pipeline_cache, &size, nullptr) != VK_SUCCESS ||
            size <= sizeof(VkPipelineCacheHeaderVersionOne) || size > 32u * 1024 * 1024) return;
        std::vector<char> binary(size);
        if (GetPipelineCacheData(device, pipeline_cache, &size, binary.data()) != VK_SUCCESS) return;
        const auto path = shader_cache / "pipeline-cache.bin";
        const auto pending = shader_cache / ("pipeline-cache-" + std::to_string(GetCurrentProcessId()) + ".tmp");
        std::ofstream output(pending, std::ios::binary | std::ios::trunc);
        output.write(binary.data(), size);
        output.close();
        if (!output || !MoveFileExW(pending.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
            std::error_code error;
            std::filesystem::remove(pending, error);
        }
    } catch (const std::exception&) {
        // A cache write must never make the game fail to exit.
    }
}
