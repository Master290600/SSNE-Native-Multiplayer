#pragma once

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <memory>
#include <vector>

#include "gc/native_path.h"
#include "gx_internal.h"
#include "ssne/gx.h"

namespace ssne::gx {

constexpr uint8_t grenade_opcode = 0xfd;
constexpr uint8_t grenade_begin = 'G';
constexpr uint8_t grenade_pickup_begin = 'P';
enum class HandGrenadeAppearance { native, projectile, pickup };
constexpr uint8_t grenade_end = 'g';

struct HandGrenadeMesh {
    struct Vertex {
        float x, y, z, u, v;
    };
    std::vector<Vertex> vertices;
    std::vector<uint16_t> indices;
    size_t metal_indices = 0;
    std::shared_ptr<Texture> metal;
    std::shared_ptr<Texture> shell;
};

inline std::shared_ptr<const HandGrenadeMesh> grenade_model;
inline std::shared_ptr<const HandGrenadeMesh> grenade_pickup_model;
inline std::atomic<bool> grenade_model_ready{false};
inline std::atomic<bool> grenade_pickup_model_ready{false};
inline std::atomic<uint64_t> grenade_texture_id{0x6000000000000001ull};
inline std::shared_ptr<const HandGrenadeMesh> grenade_scope_model;
inline const Texture* grenade_material = nullptr;
inline bool grenade_body_drawn = false;

inline std::vector<uint8_t> read_grenade_file(const std::filesystem::path& path, size_t limit) {
    std::ifstream input(gc::native_path(path), std::ios::binary | std::ios::ate);
    if (!input || input.tellg() <= 0 || uint64_t(input.tellg()) > limit) return {};
    std::vector<uint8_t> bytes(size_t(input.tellg()), uint8_t{0});
    input.seekg(0);
    if (!input.read(reinterpret_cast<char*>(bytes.data()), std::streamsize(bytes.size()))) return {};
    return bytes;
}

inline std::shared_ptr<Texture> make_grenade_texture(unsigned width, unsigned height) {
    auto result = std::make_shared<Texture>();
    result->w = int(width);
    result->h = int(height);
    result->tex_fmt = 6;
    result->id = grenade_texture_id.fetch_add(1, std::memory_order_relaxed);
    result->rgba.resize(size_t(width) * height);
    return result;
}

inline std::shared_ptr<Texture> load_grenade_texture(const std::filesystem::path& path, unsigned width,
                                                     unsigned height, std::array<unsigned, 3> color) {
    const size_t size = 18 + size_t(width) * height * 4;
    const auto bytes = read_grenade_file(path, size);
    if (bytes.size() != size || bytes[0] || bytes[1] || bytes[2] != 2 ||
        (unsigned(bytes[12]) | unsigned(bytes[13]) << 8) != width ||
        (unsigned(bytes[14]) | unsigned(bytes[15]) << 8) != height ||
        bytes[16] != 32 || bytes[17] != 0x28) return {};
    auto result = make_grenade_texture(width, height);
    for (size_t i = 0; i < result->rgba.size(); ++i) {
        const auto* px = &bytes[18 + i * 4];
        result->rgba[i] = uint32_t(px[2] * color[0] / 255)
            | uint32_t(px[1] * color[1] / 255) << 8
            | uint32_t(px[0] * color[2] / 255) << 16 | 0xff000000u;
    }
    return result;
}

inline std::shared_ptr<HandGrenadeMesh> load_grenade_mesh(const std::filesystem::path& path,
                                                         unsigned vertices, unsigned triangles, unsigned metal_indices) {
    const auto mesh = read_grenade_file(path, 1 << 16);
    constexpr std::array<uint8_t, 8> header{'S','S','2','H','G','v','1',0};
    if (mesh.size() < 20 || !std::equal(header.begin(), header.end(), mesh.begin())) return {};
    auto word = [&](size_t p) {
        return uint32_t(mesh[p]) | uint32_t(mesh[p+1]) << 8 |
               uint32_t(mesh[p+2]) << 16 | uint32_t(mesh[p+3]) << 24;
    };
    const auto count = word(8);
    const auto indices = word(12);
    const auto metal = word(16);
    if (count != vertices || indices != triangles * 3 || metal != metal_indices ||
        mesh.size() != 20 + count * 20 + indices * 2) return {};
    auto payload = std::make_shared<HandGrenadeMesh>();
    payload->vertices.reserve(count);
    payload->indices.reserve(indices);
    payload->metal_indices = metal;
    size_t offset = 20;
    for (unsigned i = 0; i < count; ++i) {
        std::array<float, 5> vertex{};
        for (auto& f : vertex) {
            f = std::bit_cast<float>(word(offset));
            if (!std::isfinite(f) || std::abs(f) > 1024.f) return {};
            offset += 4;
        }
        payload->vertices.push_back({vertex[0], vertex[1], vertex[2], vertex[3], vertex[4]});
    }
    for (unsigned i = 0; i < indices; ++i) {
        const auto v = unsigned(mesh[offset]) | unsigned(mesh[offset+1]) << 8;
        if (v >= count) return {};
        payload->indices.push_back(uint16_t(v));
        offset += 2;
    }
    return payload;
}

inline bool load_hand_grenade_model(const std::filesystem::path& profile,
                                    const std::filesystem::path& packaged) {
    std::shared_ptr<HandGrenadeMesh> projectile, pickup;
    for (const auto* root : {&profile, &packaged}) {
        if (projectile && pickup) break;
        if (root->empty()) continue;
        const auto folder = *root / "ss2-hand-grenade";
        const auto shell = load_grenade_texture(folder / "model.tga", 128, 128, {0x46, 0x5f, 0x32});
        if (!shell) continue;
        if (!projectile) {
            projectile = load_grenade_mesh(folder / "model.mesh", 165, 206, 198);
            if (projectile) {
                projectile->metal = make_grenade_texture(1, 1);
                projectile->metal->rgba[0] = 0xff484848u;
                projectile->shell = shell;
            }
        }
        if (!pickup) {
            pickup = load_grenade_mesh(folder / "pickup.mesh", 870, 870, 990);
            if (pickup) {
                pickup->metal = load_grenade_texture(folder / "pickup-metal.tga", 512, 512, {255, 255, 255});
                pickup->shell = shell;
                if (!pickup->metal) pickup.reset();
            }
        }
    }
    std::atomic_store_explicit(&grenade_model, std::shared_ptr<const HandGrenadeMesh>(projectile),
                               std::memory_order_release);
    std::atomic_store_explicit(&grenade_pickup_model, std::shared_ptr<const HandGrenadeMesh>(pickup),
                               std::memory_order_release);
    grenade_model_ready.store(bool(projectile), std::memory_order_release);
    grenade_pickup_model_ready.store(bool(pickup), std::memory_order_release);
    return projectile || pickup;
}

inline bool hand_grenade_model_loaded() {
    return grenade_model_ready.load(std::memory_order_acquire);
}

inline bool hand_grenade_pickup_model_loaded() {
    return grenade_pickup_model_ready.load(std::memory_order_acquire);
}

inline void hand_grenade_draw_scope(uint8_t marker) {
    gx_fifo_write(grenade_opcode, 1);
    gx_fifo_write(marker, 1);
}

class HandGrenadeDrawScope {
    bool active_;
public:
    explicit HandGrenadeDrawScope(HandGrenadeAppearance appearance) :
        active_(appearance != HandGrenadeAppearance::native) {
        if (active_) hand_grenade_draw_scope(appearance == HandGrenadeAppearance::pickup ?
                                              grenade_pickup_begin : grenade_begin);
    }
    HandGrenadeDrawScope(const HandGrenadeDrawScope&) = delete;
    HandGrenadeDrawScope& operator=(const HandGrenadeDrawScope&) = delete;
    ~HandGrenadeDrawScope() {
        if (active_) hand_grenade_draw_scope(grenade_end);
    }
};

inline void hand_grenade_marker(uint8_t marker) {
    const auto& model = marker == grenade_pickup_begin ? grenade_pickup_model : grenade_model;
    grenade_scope_model = marker == grenade_end ? nullptr :
        std::atomic_load_explicit(&model, std::memory_order_acquire);
    grenade_body_drawn = false;
}

inline void apply_hand_grenade_cfg(DrawCfg& cfg) {
    if (!grenade_material) return;
    cfg.stages = 1;
    // Both materials carry the original base color. Use a single texture stage.
    cfg.st[0] = {};
    constexpr uint32_t zero = 15, texture_color = 8, raster_color = 10, clamp = 1u << 19;
    cfg.st[0].cenv = clamp | zero << 12 | texture_color << 8 | raster_color << 4 | zero;
    cfg.st[0].aenv = clamp | 7u << 13 | 7u << 10 | 7u << 7 | 4u << 4;
    cfg.st[0].tex_enabled = true;
    cfg.st[0].ras_chan = 0;
    for (int i = 0; i < 4; ++i) cfg.st[0].swap_ras[i] = cfg.st[0].swap_tex[i] = i;
    cfg.tex[0] = grenade_material;
    cfg.wrap_s[0] = cfg.wrap_t[0] = 1;
    cfg.linear[0] = true;
    cfg.min_filter[0] = 4;
    cfg.su_s[0] = float(grenade_material->w);
    cfg.su_t[0] = float(grenade_material->h);
    cfg.nind = 0;
    cfg.ntex = 1;
    cfg.need_ras[0] = true;
    cfg.need_ras[1] = false;
    cfg.need_tex = 1;
    cfg.atest_always = true;
    cfg.alpha_cmp = 7u << 16 | 7u << 19;
}

inline bool draw_hand_grenade(const uint8_t* input) {
    if (!grenade_scope_model) return false;
    if (grenade_body_drawn) return true;
    // The native proxy has already installed its world matrix and projection.
    if (g.xf_reg[0x26] & 1u) return false;
    const auto matrix = ((g.cp[0x50] & 1u) ? (*input & 63u) : (g.xf_reg[0x18] & 63u)) * 4;
    const auto& mesh = *grenade_scope_model;
    const float p0 = xfr_f(0x20), p1 = xfr_f(0x21), p2 = xfr_f(0x22);
    const float p3 = xfr_f(0x23), p4 = xfr_f(0x24), p5 = xfr_f(0x25);
    static std::vector<Vtx> transformed;
    transformed.resize(mesh.vertices.size());
    for (size_t i = 0; i < mesh.vertices.size(); ++i) {
        const auto& src = mesh.vertices[i];
        auto& dst = transformed[i];
        float view[3];
        for (unsigned j = 0; j < 3; ++j) {
            const auto row = matrix + 4 * j;
            view[j] = xf_f(row) * src.x + xf_f(row + 1) * src.y + xf_f(row + 2) * src.z + xf_f(row + 3);
        }
        dst.x = p0 * view[0] + p1 * view[2];
        dst.y = p2 * view[1] + p3 * view[2];
        dst.z = p4 * view[2] + p5;
        dst.w = -view[2];
        dst.sx = dst.sy = dst.sz = 0;
        for (auto& ch : dst.color) std::fill(std::begin(ch), std::end(ch), 255.f);
        for (auto& uv : dst.tex) { uv[0] = src.u; uv[1] = src.v; uv[2] = 1.f; }
    }
    struct MaterialScope {
        uint32_t native_mode = g.bp[0];
        MaterialScope() { g.bp[0] &= ~(3u << 14); }
        ~MaterialScope() {
            g.bp[0] = native_mode;
            grenade_material = nullptr;
            g_cfg_dirty = true;
        }
    } restore;
    static std::vector<Vtx> triangles;
    const auto material = [&](size_t start, size_t finish, const Texture* texture) {
        triangles.clear();
        triangles.reserve(finish - start);
        const bool tiled = start != 0;
        for (auto j = start; j < finish; ++j) {
            auto vertex = transformed[mesh.indices[j]];
            if (tiled) for (auto& uv : vertex.tex) { uv[0] *= 4.f; uv[1] *= 3.f; }
            triangles.push_back(vertex);
        }
        grenade_material = texture;
        g_cfg_dirty = true;
        draw(PRIM_TRIANGLES, triangles);
    };
    material(0, mesh.metal_indices, mesh.metal.get());
    material(mesh.metal_indices, mesh.indices.size(), mesh.shell.get());
    grenade_body_drawn = true;
    return true;
}

} // namespace ssne::gx
