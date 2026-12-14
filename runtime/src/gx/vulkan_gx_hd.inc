// The texture pack is indexed once. Decode only referenced replacements on a
// worker and put their uploads in the next GX command buffer.
void configure_hd(const hd::TextureSettings& settings, PromptPainter painter) {
    const bool pack_changed = settings.enabled != hd_settings.enabled ||
        settings.directory != hd_settings.directory || settings.upload_scale != hd_settings.upload_scale;
    if (!pack_changed && settings.level == hd_settings.level) return;
    if (pack_changed) {
        wait_for_submission();
        for (auto& [key, resident] : hd_images) destroy(resident.image);
        hd_images.clear();
        hd_rocket_keys = {};
        hd_bytes = 0;
        if (settings.enabled) {
            hd_pack.scan(settings.directory);
            hd_levels.scan(hd_pack);
            std::ifstream variants(gc::native_path(settings.directory / "rocket-ammo.txt"));
            std::array<std::string, 3> keys;
            std::string extra;
            if (variants >> keys[0] >> keys[1] >> keys[2] && !(variants >> extra) &&
                keys[0] != keys[1] && keys[0] != keys[2] && keys[1] != keys[2] &&
                std::all_of(keys.begin(), keys.end(), [this](const auto& key) { return hd_pack.contains(key); }))
                hd_rocket_keys = std::move(keys);
            std::fprintf(stderr, "[vulkan-hd] indexed %zu textures (max_scale=%d)\n",
                         hd_pack.entries().size(), settings.upload_scale);
        }
    }
    hd_stream.reset();
    hd_matches.clear();
    hd_pending.clear();
    hd_rejected.clear();
    hd_settings = settings;
    paint_prompts = painter;
    a94_sky_active = settings.enabled && settings.level == "alevel9_4";
    a94_observed = a114_observed = 0;
    a114_sky_images = {};
    hd_sky::vulkan_capture_raw_positions.store(false, std::memory_order_relaxed);
    a114_sky_configured = settings.enabled && settings.level == "alevel11_4" && settings.upload_scale != 1 &&
        std::all_of(std::begin(hd_sky::a114_sky_faces), std::end(hd_sky::a114_sky_faces),
                    [this](const auto& face) { return hd_pack.contains(std::string(face.key)); });
    if (a114_sky_configured) {
        for (const auto& face : hd_sky::a114_sky_faces) {
            HdKey key{std::string(face.key), 0};
            const auto found = hd_pack.entries().find(key.first);
            if (hd_images.contains(key)) continue;
            hd_pending.insert(key);
            hd_stream.enqueue({std::move(key), settings.directory / face.key, found->second,
                               settings.upload_scale, {}, nullptr});
        }
    }
}

void upload_hd(Image& image, const hd::Image& asset) {
    const auto levels = std::bit_width(unsigned(std::max(asset.w, asset.h)));
    create(image, asset.w, asset.h, kColor, VK_IMAGE_ASPECT_COLOR_BIT,
           kTransfer | VK_IMAGE_USAGE_SAMPLED_BIT, levels);
    const auto bytes = asset.rgba.size() * sizeof(uint32_t);
    const auto [staging, offset] = allocate_upload(bytes);
    write(staging, asset.rgba.data(), bytes, offset);
    transition(image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
    VkBufferImageCopy base{};
    base.bufferOffset = offset;
    base.imageSubresource = {image.aspect, 0, 0, 1};
    base.imageExtent = {uint32_t(asset.w), uint32_t(asset.h), 1};
    CmdCopyBufferToImage(commands, staging.handle, image.handle, image.layout, 1, &base);

    int width = asset.w, height = asset.h;
    for (unsigned level = 1; level < levels; ++level) {
        image_barrier(image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, level - 1, 1);
        const auto next_width = std::max(1, width / 2), next_height = std::max(1, height / 2);
        VkImageBlit mip{};
        mip.srcSubresource = {image.aspect, level - 1, 0, 1};
        mip.dstSubresource = {image.aspect, level, 0, 1};
        mip.srcOffsets[1] = {width, height, 1};
        mip.dstOffsets[1] = {next_width, next_height, 1};
        CmdBlitImage(commands, image.handle, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                     image.handle, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &mip, VK_FILTER_LINEAR);
        image_barrier(image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, level - 1, 1);
        width = next_width;
        height = next_height;
    }
    image_barrier(image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, levels - 1, 1);
    image.layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
}

void drain_hd_uploads() {
    // Keep pixel transfers bounded even when the game exposes a new level all at once.
    constexpr size_t budget = 16u * 1024 * 1024;
    size_t transferred = 0;
    for (int batch = 0; batch < 16 && transferred < budget; ++batch) {
        auto ready = hd_stream.take(budget - transferred, transferred == 0);
        if (!ready) break;
        hd_pending.erase(ready->key);
        if (ready->image.rgba.empty()) {
            std::fprintf(stderr, "[vulkan-hd] rejected %s\n", ready->key.first.c_str());
            hd_rejected.insert(std::move(ready->key));
            continue;
        }
        auto& resident = hd_images[std::move(ready->key)];
        upload_hd(resident.image, ready->image);
        resident.used = render_frame;
        resident.signed_sky = ready->signed_sky;
        resident.bytes = hd::rgba8_mip_bytes(ready->image.w, ready->image.h);
        resident.extra_levels = std::bit_width(unsigned(ready->image.w / ready->original.w) - 1);
        hd_bytes += resident.bytes;
        transferred += ready->image.rgba.size() * sizeof(uint32_t);
    }
}

void trim_hd_cache() {
    constexpr size_t budget = 768u * 1024 * 1024;
    if (render_frame % 30 == 0)
        std::erase_if(hd_matches, [this](const auto& entry) { return render_frame - entry.second.used > 240; });
    while (hd_bytes > budget) {
        // Keep the current working set even if one scene exceeds the cache target.
        auto oldest = hd_images.end();
        for (auto it = hd_images.begin(); it != hd_images.end(); ++it) {
            if (render_frame - it->second.used < 16) continue;
            if (oldest == hd_images.end() || it->second.used < oldest->second.used) oldest = it;
        }
        if (oldest == hd_images.end()) break;
        hd_bytes -= oldest->second.bytes;
        destroy(oldest->second.image);
        hd_images.erase(oldest);
    }
}

Image* hd_texture_for(const Texture* source, const GpuState& state, unsigned& levels) {
    if (!hd_settings.enabled || !source || !source->pack_candidate || source->efb_copy >= 0) return nullptr;
    const auto [match, added] = hd_matches.try_emplace(source->id);
    if (added) {
        auto key = hd::replacement_key(hd_pack, *source);
        if (key != hd::netricsa_background_key && hd_pack.contains(key) &&
            (hd_levels.includes(hd_settings.level, key) ||
             (native_survival_enabled() && (hd_levels.includes("clevel5_4",key) ||
                                             hd_levels.includes("rlevel2_3",key)))))
            match->second.key = std::move(key);
    }
    match->second.used = render_frame;
    const auto& base = match->second.key;
    if (base.empty()) return nullptr;
    const auto rocket = state.rocket_ammo_mode();
    const auto key = state.netricsa() && base == hd::menu_background_key && hd_pack.contains(hd::netricsa_background_key)
        ? std::string_view(hd::netricsa_background_key)
        : rocket && rocket < hd_rocket_keys.size() && base == hd_rocket_keys[0]
            ? std::string_view(hd_rocket_keys[rocket]) : std::string_view(base);
    const bool edits = source->prompt_edits.size() && paint_prompts;
    const HdKeyView view{key, edits ? source->id : 0};
    if (const auto found = hd_images.find(view); found != hd_images.end()) {
        auto& resident = found->second;
        resident.used = render_frame;
        levels = source->mips.empty() ? 1u : std::min(resident.image.levels,
            unsigned(source->mips.size() + 1 + resident.extra_levels));
        if (!resident.traced && std::getenv("SSNE_TEST_HIDDEN") && std::getenv("SSNE_HD_TEST_MATCH_LOG")) {
            std::fprintf(stderr, "[vulkan-hd] matched %s (%ux%u, GX %dx%d)\n", found->first.first.c_str(),
                resident.image.extent.width, resident.image.extent.height, source->w, source->h);
            resident.traced = true;
        }
        return &resident.image;
    }
    if (hd_pending.size() >= 128 || hd_pending.contains(view) || hd_rejected.contains(view)) return nullptr;
    HdKey request{std::string(key), view.second};
    const auto original = hd_pack.entries().find(request.first);
    if (original == hd_pack.entries().end()) return nullptr;
    auto stock = edits || key == hd::elephant_key ? source->weak_from_this().lock() : nullptr;
    hd_pending.insert(request);
    hd_stream.enqueue({std::move(request), hd_settings.directory / key, original->second,
                       hd_settings.upload_scale, std::move(stock), edits ? paint_prompts : nullptr});
    return nullptr;
}

void update_a114_sky() {
    if (!a114_sky_configured) return;
    std::array<Image*, std::size(hd_sky::a114_sky_faces)> images{};
    bool complete = true;
    for (size_t i = 0; i < images.size(); ++i) {
        const auto found = hd_images.find(HdKeyView{hd_sky::a114_sky_faces[i].key, 0});
        if (found == hd_images.end() || !found->second.signed_sky) {
            complete = false;
            continue;
        }
        found->second.used = render_frame;
        images[i] = &found->second.image;
    }
    a114_sky_images = complete ? images : decltype(images){};
    hd_sky::vulkan_capture_raw_positions.store(complete, std::memory_order_relaxed);
}

int a94_face_for(const Texture* texture) const {
    if (!texture) return -1;
    const auto found = hd_matches.find(texture->id);
    if (found == hd_matches.end()) return -1;
    const auto first = std::begin(hd::a9_sky_face_keys), last = std::end(hd::a9_sky_face_keys);
    const auto face = std::find(first, last, found->second.key);
    return face == last ? -1 : int(face - first);
}

void draw_with_sky(const GpuFrame& frame, const GpuCmd& c, unsigned shader) {
    const auto& st = frame.states[c.state];
    if (a114_sky_images.front()) {
        const auto group = hd_sky::a114_draw_group(frame, c, st);
        if (group.count) {
            GpuCmd part = c;
            part.idx_count = 6;
            for (unsigned i = 0; i < group.count; ++i, part.idx_first += 6)
                draw(frame, part, shader, group.face[i]);
            return;
        }
    }
    if (a94_sky_active && hd_sky::a94_sky_context(c, st, st.cfg.tex[0] != nullptr)) {
        unsigned levels = 0;
        if (hd_texture_for(st.cfg.tex[0], st, levels) && a94_face_for(st.cfg.tex[0]) >= 0 &&
            !hd_sky::a94_negative_sky_uv(hd_sky::a9_sky_bounds(frame, c, st.vcfg, st.xf))) {
            const auto quad = hd_sky::a94_find_sky_quad(frame, c, st);
            if (quad < c.idx_count) {
                GpuCmd part = c;
                if (quad) {
                    part.idx_count = quad;
                    draw(frame, part, shader);
                }
                part.idx_first = c.idx_first + quad;
                part.idx_count = 6;
                draw(frame, part, shader);
                if (quad + 6 < c.idx_count) {
                    part.idx_first += 6;
                    part.idx_count = c.idx_count - quad - 6;
                    draw(frame, part, shader);
                }
                return;
            }
        }
    }
    draw(frame, c, shader);
}
