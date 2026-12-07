// Rendering at the destination atlas resolution keeps the original icon source
// available before the stock PAL slot's downsampling step.
struct LabelGlyph {
    uint16_t offset;
    uint8_t width, height;
    int8_t left, top;
    uint16_t advance;
};
#include "prompt_labels.inc"

constexpr uint32_t rgba(uint8_t r, uint8_t g, uint8_t b) {
    return 0xff000000u | r | uint32_t(g) << 8 | uint32_t(b) << 16;
}

void overlay(uint32_t& dst, uint32_t rgb, float coverage) {
    const float a = std::clamp(coverage, 0.0f, 1.0f);
    if (a == 0) return;
    const float old = (dst >> 24) / 255.0f * (1 - a);
    const float total = old + a;
    uint32_t result = uint32_t(std::lround(255 * total)) << 24;
    for (unsigned shift : {0u, 8u, 16u}) {
        const float color = (((rgb >> shift) & 255) * a + ((dst >> shift) & 255) * old) / total;
        result |= uint32_t(std::lround(color)) << shift;
    }
    dst = result;
}

Rect scale_rect(PromptRect rect, int scale) {
    return {rect.x * scale, rect.y * scale, rect.w * scale, rect.h * scale};
}

void paint_prebuilt(std::vector<uint32_t>& pixels, int stride, const Rect& cell, const PromptIcon& icon,
                    int height) {
    double sy = std::min(cell.h, height) / double(icon.h), sx = sy;
    if (icon.w * sx > cell.w) {
        sx = double(cell.w) / icon.w;
        sy = std::min(sy, sx / .85);
    }
    const int w = std::min(cell.w, std::max(1, int(std::lround(icon.w * sx))));
    const int h = std::min(cell.h, std::max(1, int(std::lround(icon.h * sy))));
    const int ox = cell.x + (cell.w - w) / 2, oy = cell.y + (cell.h - h) / 2;
    for (int y = 0; y < h; ++y) {
        const float v = std::clamp((y + .5f) * icon.h / h - .5f, 0.0f, float(icon.h - 1));
        const int iy = int(v), jy = std::min(iy + 1, icon.h - 1);
        for (int x = 0; x < w; ++x) {
            const float u = std::clamp((x + .5f) * icon.w / w - .5f, 0.0f, float(icon.w - 1));
            const int ix = int(u), jx = std::min(ix + 1, icon.w - 1);
            const float dx = u - ix, dy = v - iy;
            const float weights[]{(1 - dx) * (1 - dy), dx * (1 - dy), (1 - dx) * dy, dx * dy};
            const uint8_t* samples[]{icon.rgba + (size_t(iy) * icon.w + ix) * 4,
                                     icon.rgba + (size_t(iy) * icon.w + jx) * 4,
                                     icon.rgba + (size_t(jy) * icon.w + ix) * 4,
                                     icon.rgba + (size_t(jy) * icon.w + jx) * 4};
            float opacity = 0, rgb[3]{};
            for (int n = 0; n < 4; ++n) {
                const float weight = samples[n][3] * weights[n];
                opacity += weight;
                for (int c = 0; c < 3; ++c) rgb[c] += samples[n][c] * weight;
            }
            if (opacity <= 0) continue;
            pixels[size_t(oy + y) * stride + ox + x] =
                uint32_t(std::lround(opacity)) << 24 | uint32_t(std::lround(rgb[0] / opacity)) |
                uint32_t(std::lround(rgb[1] / opacity)) << 8 | uint32_t(std::lround(rgb[2] / opacity)) << 16;
        }
    }
}

const LabelGlyph& label_glyph(unsigned char ch) {
    return label_glyphs[(ch >= 32 && ch < 127 ? ch : '?') - 32];
}

float sample_label(const LabelGlyph& glyph, float x, float y) {
    const int sx = int(std::floor(x)), sy = int(std::floor(y));
    auto alpha = [&](int px, int py) {
        return px < 0 || py < 0 || px >= glyph.width || py >= glyph.height ? 0.0f
             : label_coverage[glyph.offset + size_t(py) * glyph.width + px] / 255.0f;
    };
    const float u = x - sx, v = y - sy;
    return (alpha(sx, sy) * (1 - u) + alpha(sx + 1, sy) * u) * (1 - v) +
           (alpha(sx, sy + 1) * (1 - u) + alpha(sx + 1, sy + 1) * u) * v;
}

void paint_label(std::vector<uint32_t>& pixels, int stride, const Rect& cell, std::string_view label,
                 float width, float height, float center_y, uint32_t color) {
    float advance = 0;
    int top = 0, bottom = 0;
    for (unsigned char ch : label) {
        const auto& g = label_glyph(ch);
        advance += g.advance / 64.0f;
        top = std::min(top, int(g.top));
        bottom = std::max(bottom, int(g.top) + g.height);
    }
    if (!advance || top == bottom) return;
    const float scale = std::min(width / advance, height / (bottom - top));
    const float baseline = center_y - (top + bottom) * .5f * scale;
    float pen = cell.x + (cell.w - advance * scale) * .5f;
    for (unsigned char ch : label) {
        const auto& g = label_glyph(ch);
        const float left = pen + g.left * scale, upper = baseline + g.top * scale;
        const int x0 = std::max(cell.x, int(std::floor(left)) - 1);
        const int y0 = std::max(cell.y, int(std::floor(upper)) - 1);
        const int x1 = std::min(cell.x + cell.w, int(std::ceil(left + g.width * scale)) + 1);
        const int y1 = std::min(cell.y + cell.h, int(std::ceil(upper + g.height * scale)) + 1);
        for (int y = y0; y < y1; ++y)
            for (int x = x0; x < x1; ++x)
                overlay(pixels[size_t(y) * stride + x], color,
                        sample_label(g, (x + .5f - left) / scale - .5f, (y + .5f - upper) / scale - .5f));
        pen += g.advance / 64.0f * scale;
    }
}

float rounded_coverage(float x, float y, float half_w, float half_h, float radius) {
    const float dx = std::abs(x) - half_w + radius, dy = std::abs(y) - half_h + radius;
    const float outside = std::hypot(std::max(0.0f, dx), std::max(0.0f, dy));
    return std::clamp(.5f - (outside + std::min(std::max(dx, dy), 0.0f) - radius), 0.0f, 1.0f);
}

void paint_keycap(std::vector<uint32_t>& pixels, int stride, const Rect& cell, int scale,
                  int icon_height, std::string_view label) {
    const float hw = (cell.w - 2 * scale) * .5f, hh = (std::min(cell.h, icon_height) - 2 * scale) * .5f;
    if (hw <= 2 * scale || hh <= 2 * scale) return;
    const float radius = std::min(hw, hh) * .38f, border = 1.1f * scale, lip = 1.8f * scale;
    for (int y = 0; y < cell.h; ++y)
        for (int x = 0; x < cell.w; ++x) {
            const float px = x + .5f - cell.w * .5f, py = y + .5f - cell.h * .5f;
            uint32_t& dst = pixels[size_t(cell.y + y) * stride + cell.x + x];
            overlay(dst, rgba(25, 25, 25), rounded_coverage(px, py, hw, hh, radius));
            overlay(dst, rgba(165, 165, 165), rounded_coverage(px, py, hw - border, hh - border, radius - border));
            overlay(dst, rgba(235, 235, 235), rounded_coverage(px, py + lip * .5f, hw - border,
                    hh - border - lip * .5f, radius - border));
        }
    paint_label(pixels, stride, cell, label, (hw - border) * 1.67f, (hh - border) * .96f,
                cell.y + cell.h * .5f - lip * .5f, rgba(30, 30, 30));
}

void paint_gamecube(std::vector<uint32_t>& pixels, int stride, const Rect& cell, int scale, int button) {
    // Keep the PAL face colours and the distinct shoulder and Z silhouettes.
    constexpr std::string_view names[]{"A", "B", "X", "Y", "Z", "Start", "L", "R"};
    constexpr uint32_t colors[]{rgba(22, 152, 74), rgba(191, 45, 50), rgba(157, 170, 197),
                                rgba(157, 170, 197), rgba(126, 87, 181), rgba(132, 141, 160),
                                rgba(145, 159, 189), rgba(145, 159, 189)};
    if (button < 0 || button >= int(std::size(names))) return;
    float hw = (cell.w - 2 * scale) * .5f, hh = (cell.h - 2 * scale) * .5f;
    if (button <= ssne::GLYPH_B || button == ssne::GLYPH_START) hw = hh = std::min(hw, hh);
    if (hw <= 2 * scale || hh <= 2 * scale) return;
    const float radius = std::min(hw, hh) * (button <= ssne::GLYPH_Y ? 1.0f : .65f);
    const float border = std::min(hw, hh) * .16f;
    for (int y = 0; y < cell.h; ++y)
        for (int x = 0; x < cell.w; ++x) {
            const float px = x + .5f - cell.w * .5f, py = y + .5f - cell.h * .5f;
            uint32_t& dst = pixels[size_t(cell.y + y) * stride + cell.x + x];
            overlay(dst, rgba(24, 25, 35), rounded_coverage(px, py, hw, hh, radius));
            const float face_alpha = rounded_coverage(px, py, hw - border, hh - border, radius - border);
            overlay(dst, colors[button], face_alpha);
            overlay(dst, rgba(247, 247, 255), face_alpha * std::clamp(-py / hh, 0.0f, 1.0f) * .34f);
            overlay(dst, rgba(20, 15, 30), face_alpha * std::clamp(py / hh, 0.0f, 1.0f) * .24f);
        }
    const uint32_t ink = button <= ssne::GLYPH_B || button == ssne::GLYPH_Z ? rgba(245, 245, 253) : rgba(42, 44, 56);
    paint_label(pixels, stride, cell, names[button], hw * 1.30f, hh, cell.y + cell.h * .50f, ink);
}
