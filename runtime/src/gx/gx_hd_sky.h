#pragma once

#include "gx_gpu_frame.h"
#include "hd_texture_runtime.h"
#include "gc/sha256.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>

namespace ssne::gx::hd_sky {

inline std::atomic<bool> vulkan_capture_raw_positions{false};

struct A114SkyFace {
    std::string_view key;
    std::string_view rgba_sha256;
    const char* plane;
};
inline constexpr A114SkyFace a114_sky_faces[] = {
    {"gx1_512x512_d6785b1e21530cc5.tga", "33cd0d494dc26464600425884799e50218ae5d1a37e3bc3dd2ff84dc9ad1671d", "z=-317"},
    {"gx1_512x512_563813ec20801c32.tga", "41353af283142a3c00286b7aaae330060c0e8a5460b3afe917c31d5b9c5c1e55", "x=1885"},
    {"gx1_512x512_bb3af7d50dd2abe3.tga", "f2035e4be25f96561186c03deb326806d79ddab30ee01d22d2548b4b58af7efd", "z=-67"},
    {"gx1_512x512_866f329cbb86d3a0.tga", "83147901c5974107bab78768a19728ef10ece4d1214967735f9569599526a4cf", "x=1635"},
    {"gx1_512x512_9f72d3919eb46259.tga", "be6322d21f024a98aafd3ed5f004bc0703df7683a2dd61e2196ee17223c57282", "y=256"},
};

inline int a114_dependency(std::string_view key) {
    for (size_t i = 0; i < std::size(a114_sky_faces); ++i) {
        if (key == a114_sky_faces[i].key) return int(i);
    }
    return -1;
}

inline bool a114_asset_matches(int face, const gx::hd::Image& image) {
    if (face < 0 || image.w != 1024 || image.h != 1024) return false;
    gc::Sha256 digest;
    digest.update(image.rgba.data(), image.rgba.size() * sizeof(uint32_t));
    return gc::Sha256::hex(digest.finish()) == a114_sky_faces[face].rgba_sha256;
}
struct A9SkyBounds {
    float u_min = 1e6f, u_max = -1e6f, v_min = 1e6f, v_max = -1e6f;
    unsigned corners = 0;
    bool valid = false;
};
constexpr float a9_sky_epsilon = .001f;

// Evaluate the actual first direct GPU texgen used by these draws, as gen_vs_tl does.
// A changed texgen/source falls back to original addressing.
inline A9SkyBounds a9_sky_bounds(const GpuFrame& f, const GpuCmd& cmd, const GpuVcfg& vc, const GpuXf& xf) {
    A9SkyBounds bounds;
    if (vc.mode != 1 || !vc.ntg || !cmd.vcount || cmd.vcount > 64 || !cmd.idx_count ||
        size_t(cmd.idx_first) + cmd.idx_count > f.idx.size() ||
        cmd.vtx_off + size_t(cmd.vcount) * cmd.stride > f.vtx.size()) return bounds;
    const uint32_t tg = vc.tg[0], src = (tg >> 3) & 31;
    if ((tg & 7) != 0 || src < 5 || src > 12) return bounds;
    const auto layout = gpu_vtx_layout(vc.attrs);
    const int offset = layout.tc[src - 5];
    if (offset < 0 || unsigned(offset) + 8 > cmd.stride) return bounds;
    const bool stq = tg & (1u << 8), normalize = tg & (1u << 10);
    const auto row = [](const float* mat, int r, float s, float t, float q) {
        mat += r * 4;
        return mat[0] * s + mat[1] * t + mat[2] * q + mat[3];
    };
    for (uint32_t i = 0; i < cmd.idx_count; ++i) {
        const uint32_t vertex = f.idx[cmd.idx_first + i];
        if (vertex >= cmd.vcount) return {};
        float uv[2];
        memcpy(uv, f.vtx.data() + cmd.vtx_off + size_t(vertex) * cmd.stride + offset, sizeof uv);
        float s = row(xf.tm[0], 0, uv[0], uv[1], 1.f);
        float t = row(xf.tm[0], 1, uv[0], uv[1], 1.f);
        float q = stq ? row(xf.tm[0], 2, uv[0], uv[1], 1.f) : 1.f;
        if (vc.dual) {
            if (normalize) {
                const float length = std::sqrt(s * s + t * t + q * q);
                if (length > 0) { s /= length; t /= length; q /= length; }
            }
            const float s2 = row(xf.pm[0], 0, s, t, q), t2 = row(xf.pm[0], 1, s, t, q);
            q = stq ? row(xf.pm[0], 2, s, t, q) : 1.f;
            s = s2; t = t2;
        }
        if (!std::isfinite(q) || std::abs(q) < 1e-6f) return {};
        const float u = s / q, v = t / q;
        if (!std::isfinite(u) || !std::isfinite(v)) return {};
        bounds.u_min = std::min(bounds.u_min, u); bounds.u_max = std::max(bounds.u_max, u);
        bounds.v_min = std::min(bounds.v_min, v); bounds.v_max = std::max(bounds.v_max, v);
        const int col = std::abs(u) <= a9_sky_epsilon ? 0 : std::abs(u - 1.f) <= a9_sky_epsilon ? 1 : -1;
        const int row = std::abs(v + 1.f) <= a9_sky_epsilon ? 0 : std::abs(v) <= a9_sky_epsilon ? 1 : -1;
        if (col >= 0 && row >= 0) bounds.corners |= 1u << (row * 2 + col);
    }
    bounds.valid = true;
    return bounds;
}

inline bool a94_sky_context(const GpuCmd& cmd, const GpuState& st, bool selected) {
    const auto& c = st.cfg;
    if (!selected || !cmd.zsnap || c.nind || c.su_s[0] != 512.f || c.su_t[0] != 512.f ||
        c.wrap_s[0] != 1 || c.wrap_t[0] != 1 || !c.linear[0] || c.min_filter[0] != 4 ||
        !c.stages || !c.st[0].tex_enabled) return false;
    for (int i = 0; i < c.stages; ++i) {
        const auto& stage = c.st[i];
        if (stage.ind || (stage.tex_enabled && (stage.texmap != 0 || stage.texcoord != 0))) return false;
    }
    return true;
}

inline bool a94_negative_sky_uv(const A9SkyBounds& uv) {
    constexpr float epsilon = a9_sky_epsilon;
    return uv.valid && uv.u_min >= -epsilon && uv.u_max <= 1.f + epsilon &&
           uv.v_min >= -1.f - epsilon && uv.v_max <= epsilon && uv.v_min < -epsilon;
}

// The +Z HD key may be submitted with another primitive using the same sampler
// and texture. Only separate an exact indexed corner quad from a mixed command.
inline uint32_t a94_find_sky_quad(const GpuFrame& f, const GpuCmd& cmd, const GpuState& st) {
    if (cmd.idx_count < 9 || cmd.idx_count > 192 || size_t(cmd.idx_first) + cmd.idx_count > f.idx.size())
        return cmd.idx_count;
    for (uint32_t offset = 0; offset + 6 <= cmd.idx_count; offset += 3) {
        const uint32_t* index = f.idx.data() + cmd.idx_first + offset;
        if (index[0] != index[3] || index[2] != index[4]) continue;
        GpuCmd quad = cmd;
        quad.idx_first += offset;
        quad.idx_count = 6;
        const auto bounds = a9_sky_bounds(f, quad, st.vcfg, st.xf);
        if (bounds.corners == 0xf && a94_negative_sky_uv(bounds)) return offset;
    }
    return cmd.idx_count;
}

inline void a94_sky_normalize(const GpuVcfg& vc, GpuXf& xf) {
    // Applying t' = t + q keeps interpolation and derivatives in the old period.
    // The projected coordinate then becomes V+1 immediately before clamp.
    float* matrix = vc.dual ? xf.pm[0] : xf.tm[0];
    if (vc.tg[0] & (1u << 8)) {
        for (int i = 0; i < 4; ++i) matrix[4 + i] += matrix[8 + i];
    } else {
        matrix[7] += 1.f;
    }
}


constexpr int a114_detect = -2;
constexpr int a114_stock = -1;
constexpr int a114_signed_floor = 5;

struct A114Quad {
    unsigned xyz_corner[4];
    float uv[4][2];
};
constexpr float a114_native_v_bias = 1.f / 2048.f;
constexpr float a114_uv_epsilon = .0002f;
constexpr A114Quad a114_quad(unsigned a, unsigned b, unsigned c, unsigned d) {
    return {{a, b, c, d}, {{1.f, a114_native_v_bias}, {0.f, 0.f}, {0.f, -1.f}, {1.f, -1.f}}};
}
// World-corner number = x + 2*y + 4*z, with 0 for each minimum axis value.
// The Clevel5 donors in this order correspond to z-min, x-max, z-max, x-min, cap.
inline constexpr A114Quad a114_geometry[] = {
    a114_quad(0, 1, 3, 2),
    a114_quad(1, 5, 7, 3),
    a114_quad(5, 4, 6, 7),
    a114_quad(4, 0, 2, 6),
    a114_quad(6, 2, 3, 7),
    {{0, 4, 5, 1}, {{1.f, -1.8330078125f}, {1.f, -.16650390625f},
                     {0.f, -.16650390625f}, {0.f, -1.8330078125f}}},
};

inline bool a114_matches_quad(const GpuFrame& f, const GpuCmd& cmd, const GpuState& st,
                       uint32_t offset, const A114Quad& expected) {
    const int raw_pos = gpu_vtx_layout(st.vcfg.attrs).rpos;
    const size_t first = size_t(cmd.idx_first) + offset;
    if (raw_pos < 0 || unsigned(raw_pos) + 12 > cmd.stride || offset + 6 > cmd.idx_count ||
        first + 6 > f.idx.size() || cmd.vtx_off + size_t(cmd.vcount) * cmd.stride > f.vtx.size())
        return false;
    const uint32_t* indices = f.idx.data() + first;
    if (indices[0] != indices[3] || indices[2] != indices[4]) return false;
    constexpr unsigned locations[] = {0, 1, 2, 5};
    GpuCmd one = cmd;
    one.idx_count = 1;
    for (unsigned i = 0; i < std::size(locations); ++i) {
        const unsigned location = locations[i], vertex = indices[location];
        if (vertex >= cmd.vcount) return false;
        const auto corner = expected.xyz_corner[i];
        float p[3];
        memcpy(p, f.vtx.data() + cmd.vtx_off + size_t(vertex) * cmd.stride + raw_pos, sizeof p);
        const float x = corner & 1 ? 1885.f : 1635.f;
        const float y = corner & 2 ? 256.f : 106.f;
        const float z = corner & 4 ? -67.f : -317.f;
        if (!(std::abs(p[0] - x) <= .001f && std::abs(p[1] - y) <= .001f && std::abs(p[2] - z) <= .001f))
            return false;
        one.idx_first = uint32_t(first + location);
        const auto uv = a9_sky_bounds(f, one, st.vcfg, st.xf);
        if (!uv.valid || std::abs(uv.u_min - expected.uv[i][0]) > a114_uv_epsilon ||
            std::abs(uv.v_min - expected.uv[i][1]) > a114_uv_epsilon) return false;
    }
    return true;
}

inline bool a114_draw_context(const GpuCmd& cmd, const GpuState& st, const Texture& texture) {
    const auto& c = st.cfg;
    if (!cmd.zsnap || !st.perspective || st.local_ui || st.vcfg.mode != 1 || st.vcfg.ntg != 1 ||
        st.vcfg.tg[0] != 40 || !(st.vcfg.attrs & VA_RPOS) || texture.efb_copy >= 0 ||
        c.nind || c.su_s[0] != float(texture.w) || c.su_t[0] != float(texture.h) ||
        c.wrap_s[0] != 1 || c.wrap_t[0] != 1 || !c.linear[0] || !c.stages || !c.st[0].tex_enabled)
        return false;
    for (int i = 0; i < c.stages; ++i) {
        const auto& stage = c.st[i];
        if (stage.ind || (stage.tex_enabled && (stage.texmap != 0 || stage.texcoord != 0))) return false;
    }
    return true;
}

inline bool a114_expected_stock(const Texture& texture, bool cap) {
    // Hash the two known original pixel arrays only after a signed geometry
    // match, once per decoded Texture identity.
    static thread_local std::array<std::pair<uint64_t, bool>, 2> known{};
    auto& [id, valid] = known[cap];
    if (id == texture.id && id != 0) return valid;
    id = texture.id;
    constexpr const char* signature[] = {
        "gx1_256x256_9aeabf700384dbe4.tga", "gx1_256x256_d8e5181643fbc791.tga",
    };
    valid = gx::hd::filename(texture.w, texture.h, texture.rgba) == signature[cap];
    return valid;
}

struct A114DrawGroup {
    std::array<int, 3> face{};
    unsigned count = 0;
};

inline A114DrawGroup a114_draw_group(const GpuFrame& f, const GpuCmd& cmd, const GpuState& st) {
    const auto* texture = st.cfg.tex[0];
    // The recorder checks the exact BP format before including raw positions.
    // The regular RAM decoder does not populate Texture::tex_fmt.
    if (!texture || !texture->pack_candidate) return {};
    const bool white = texture->w == 2 && texture->h == 2;
    const bool sky = texture->w == 256 && texture->h == 256;
    if (!(white || sky) || !((cmd.idx_count == 6 && cmd.vcount == 4) ||
                            (cmd.idx_count == 12 && cmd.vcount == 8) ||
                            (cmd.idx_count == 18 && cmd.vcount == 12)) ||
        !a114_draw_context(cmd, st, *texture)) return {};
    const auto matches = [&](unsigned offset, int face) {
        return a114_matches_quad(f, cmd, st, offset, a114_geometry[face]);
    };
    if (white && st.cfg.min_filter[0] == 4 && texture->rgba.size() == 4 &&
        std::all_of(texture->rgba.begin(), texture->rgba.end(), [](uint32_t p) { return p == 0xffffffffu; })) {
        if (cmd.idx_count == 12 && matches(0, a114_signed_floor) && matches(6, 2))
            return {{a114_signed_floor, 2}, 2};
        if (cmd.idx_count == 6 && matches(0, 2)) return {{2}, 1};
        return {};
    }
    if (!sky || texture->rgba.size() != 256u * 256u || st.cfg.min_filter[0] != 6) return {};
    if (cmd.idx_count == 18 && matches(0, 3) && matches(6, 0) && matches(12, 1) &&
        a114_expected_stock(*texture, false)) return {{3, 0, 1}, 3};
    if (cmd.idx_count != 6) return {};
    for (int face : {0, 1, 3, 4}) {
        if (matches(0, face) && a114_expected_stock(*texture, face == 4)) return {{face}, 1};
    }
    return {};
}

} // namespace ssne::gx::hd_sky
