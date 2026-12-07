// Button prompts: the game draws its controller buttons (A, B, X, Y, Z, L, R) as glyphs of its two text fonts
// (512x256 texture atlases). When the player uses another controller (or the keyboard and mouse), the port asks for
// those glyphs to be replaced with matching controller buttons, keycaps or mouse buttons. Keep the low-resolution
// repaint for the stock renderer. The HD renderer uses the same slot and draw list with the original icon art.
//
// GameCube A can stand for two pad buttons (with the Xbox layout, the jump button also selects in menus and X is
// "use" in gameplay), so there is one map for menus/cutscenes and one for player control; the atlas is decoded
// again (texture cache key variant) whenever the map in effect changes.
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <atomic>
#include <cmath>
#include <cstring>
#include <mutex>
#include <string_view>
#include <unordered_set>

#include "gx_internal.h"
#include "ssne/runtime.h"
#include "ssne/input_glyphs.h"

namespace ssne::gx {
namespace {

struct PromptIcon { int w, h; const uint8_t* rgba; };
#include "prompt_icons.inc"
constexpr int kIconCount = int(sizeof(kPromptIcons) / sizeof(kPromptIcons[0]));

// Glyph rectangles in the two font atlases, in GameCube button order A, B, X, Y, Z, L, R.
struct Rect { int x, y, w, h; };
// Icons are painted one height per atlas, whichever GameCube button they replace, so they look alike (fitted to each
// button's rectangle instead, a keycap on A's 30 x 30 was half again as big as one on X's 22 x 32 or Y's 32 x 22):
// 20 in the menus (the lowest rectangle there), 26 in the large font of the gameplay hints. Where a rectangle is too
// narrow the icon is narrowed by up to 15%; where it is too low the icon is as high as it allows.
struct Layout { int tw, th; Rect slot[7]; int icon_h; };  // texture size; slots with w = 0 are absent; icon height
const Layout kLayouts[3] = {
    {512, 256, {{480, 2, 30, 30}, {2, 2, 30, 30}, {87, 2, 22, 32}, {203, 7, 32, 22}, {35, 4, 46, 17}, {160, 4, 40, 25},
      {117, 4, 40, 25}}, 20},  // menu / HUD font
    {512, 256, {{242, 121, 28, 29}, {88, 122, 29, 29}, {32, 136, 22, 32}, {134, 186, 30, 21}, {1, 175, 44, 15},
      {210, 188, 38, 23}, {67, 190, 38, 23}}, 26},  // large font
    {256, 128, {{48, 18, 28, 28}, {80, 17, 28, 28}, {6, 46, 20, 31}, {69, 51, 30, 20}, {1, 20, 44, 17}, {}, {}}, 20},
    // front-end sprite sheet (menu button bar)
};

void remember_hd_prompt(Texture& texture, int button, PromptRect glyph, int icon, int height,
                        std::string label = {}) {
    if (!texture.hd_prompt_key) return;
    // The full GUI patches have antialiasing and glow outside the physical button glyph.
    constexpr PromptRect gui_cells[] = {
        {46, 16, 32, 29}, {78, 15, 32, 30}, {0, 45, 32, 32}, {68, 45, 32, 32},
        {0, 17, 46, 22}, {32, 46, 32, 32}, {}, {},
    };
    const auto background = texture.w == 256 && button >= 0 && button < ssne::GLYPH_COUNT &&
        gui_cells[button].w ? gui_cells[button] : glyph;
    texture.prompt_edits.push_back({glyph, background, button, icon, height, std::move(label)});
}

std::mutex g_mutex;
uint8_t g_map[2][7] = {};        // [0] menus / cutscenes, [1] player control; 0 = GameCube glyph
ssne::HdPromptBindings g_hd_bindings[2];
std::atomic<uint32_t> g_generation{0};
std::atomic<bool> g_active{false};
std::unordered_set<uint32_t> g_atlas_samples;  // fingerprints of atlases seen (game thread only)

bool is_green(uint32_t c) { int r = c & 255, g = (c >> 8) & 255, b = (c >> 16) & 255, a = c >> 24; return a > 200 && g > r + 60 && g > b + 30; }
bool is_red(uint32_t c) { int r = c & 255, g = (c >> 8) & 255, b = (c >> 16) & 255, a = c >> 24; return a > 200 && r > g + 60 && r > b + 60; }

int count_in(const Texture& t, const Rect& r, bool (*pred)(uint32_t)) {
    int n = 0;
    for (int y = r.y; y < r.y + r.h; y++)
        for (int x = r.x; x < r.x + r.w; x++) n += pred(t.rgba[size_t(y) * t.w + x]);
    return n;
}

// The atlas is recognized by its green A and red B glyphs (at least a third of each rectangle in that color).
int find_layout(const Texture& t) {
    if (t.rgba.size() < size_t(t.w) * t.h) return -1;
    for (int i = 0; i < 3; i++) {
        if (t.w != kLayouts[i].tw || t.h != kLayouts[i].th) continue;
        const Rect& a = kLayouts[i].slot[0];
        const Rect& b = kLayouts[i].slot[1];
        if (count_in(t, a, is_green) * 3 > a.w * a.h && count_in(t, b, is_red) * 3 > b.w * b.h) return i;
    }
    return -1;
}

// Paints icon `id` into rectangle r of a 512-wide RGBA atlas, `height` high (see Layout; box-filtered resample).
void paint(std::vector<uint32_t>& px, int stride, const Rect& r, int id, int height) {
    // clear the GameCube glyph (and the faint antialiasing pixels around it)
    for (int y = r.y - 1; y <= r.y + r.h; y++)
        for (int x = r.x - 1; x <= r.x + r.w; x++) {
            if (x < 0 || y < 0 || x >= stride || size_t(y) * stride + x >= px.size()) continue;
            bool inside = x >= r.x && x < r.x + r.w && y >= r.y && y < r.y + r.h;
            uint32_t& c = px[size_t(y) * stride + x];
            if (inside || (c >> 24) < 64) c = 0;
        }
    if (id <= 0 || id >= kIconCount) return;
    const PromptIcon& ic = kPromptIcons[id];
    double s = std::min(r.h, height) / double(ic.h), sw = s;  // vertical / horizontal scale
    if (ic.w * sw > r.w) {
        sw = double(r.w) / ic.w;
        if (sw < s * 0.85) s = sw / 0.85;
    }
    int dw = std::max(1, int(std::lround(ic.w * sw))), dh = std::max(1, int(std::lround(ic.h * s)));
    int ox = r.x + (r.w - dw) / 2, oy = r.y + (r.h - dh) / 2;
    for (int y = 0; y < dh; y++)
        for (int x = 0; x < dw; x++) {
            // source area covered by this destination pixel
            double sx0 = x / sw, sx1 = (x + 1) / sw, sy0 = y / s, sy1 = (y + 1) / s;
            double acc[4] = {}, wsum = 0;
            for (int sy = int(sy0); sy < std::min(ic.h, int(std::ceil(sy1))); sy++)
                for (int sx = int(sx0); sx < std::min(ic.w, int(std::ceil(sx1))); sx++) {
                    double wx = std::min(sx1, sx + 1.0) - std::max(sx0, double(sx));
                    double wy = std::min(sy1, sy + 1.0) - std::max(sy0, double(sy));
                    double w = wx * wy;
                    if (w <= 0) continue;
                    const uint8_t* p = ic.rgba + (size_t(sy) * ic.w + sx) * 4;
                    double a = p[3] / 255.0;
                    acc[0] += p[0] * a * w; acc[1] += p[1] * a * w; acc[2] += p[2] * a * w; acc[3] += a * w;
                    wsum += w;
                }
            if (wsum <= 0 || acc[3] <= 0) continue;
            double a = acc[3] / wsum;
            uint32_t cr = uint32_t(std::clamp(acc[0] / acc[3], 0.0, 255.0)), cg = uint32_t(std::clamp(acc[1] / acc[3], 0.0, 255.0));
            uint32_t cb = uint32_t(std::clamp(acc[2] / acc[3], 0.0, 255.0)), ca = uint32_t(std::lround(a * 255));
            int X = ox + x, Y = oy + y;
            px[size_t(Y) * stride + X] = cr | cg << 8 | cb << 16 | ca << 24;
        }
}

#include "hd_prompt_art.inc"

constexpr int gameplay_buttons[]{ssne::GLYPH_A, ssne::GLYPH_B, ssne::GLYPH_X, ssne::GLYPH_Y,
                                 ssne::GLYPH_Z, ssne::GLYPH_L, ssne::GLYPH_R};

int legacy_icon(ssne::GlyphShape shape) {
    using Shape = ssne::GlyphShape;
    switch (shape) {
    case Shape::MouseLeft: return ssne::MS_LEFT;
    case Shape::MouseRight: return ssne::MS_RIGHT;
    case Shape::MouseMiddle: return ssne::MS_MIDDLE;
    case Shape::WheelUp: return ssne::MS_WHEEL_UP;
    case Shape::WheelDown: return ssne::MS_WHEEL_DOWN;
    case Shape::Cross: return ssne::PS_CROSS;
    case Shape::Circle: return ssne::PS_CIRCLE;
    case Shape::Square: return ssne::PS_SQUARE;
    case Shape::Triangle: return ssne::PS_TRIANGLE;
    default: return 0;
    }
}

int current_map() { return ssne::player_control_active() && !ssne::local_pause_menu_open() ? 1 : 0; }
uint32_t generation() { return g_generation.load()+uint32_t(ssne::input_glyph_config()->revision); }

} // namespace

uint32_t prompt_variant(uint32_t sample) {
    if ((!g_active.load() && !ssne::input_glyph_config()->enabled) || !g_atlas_samples.count(sample)) return 0;
    return (generation() << 1 | uint32_t(current_map())) + 1;
}

bool paint_hd_prompts(const Texture& source, int width, int height, std::vector<uint32_t>& pixels) {
    if (source.w <= 0 || source.h <= 0 || pixels.size() != size_t(width) * height) return false;
    const int scale = width / source.w;
    if (scale < 1 || width != source.w * scale || height != source.h * scale) return false;
    auto inside = [width, height](const Rect& r) {
        return r.x >= 0 && r.y >= 0 && r.w > 0 && r.h > 0 && r.x + r.w <= width && r.y + r.h <= height;
    };
    for (const auto& edit : source.prompt_edits) {
        if (!inside(scale_rect(edit.glyph, scale)) || !inside(scale_rect(edit.background, scale))) return false;
    }
    for (const auto& edit : source.prompt_edits) {
        const auto rect = scale_rect(edit.background, scale);
        for (int y = rect.y; y < rect.y + rect.h; ++y)
            std::fill_n(pixels.data() + size_t(y) * width + rect.x, rect.w, 0);
    }
    static const bool trace = std::getenv("SSNE_TEST_HIDDEN") && std::getenv("SSNE_HD_TEST_MATCH_LOG");
    for (const auto& edit : source.prompt_edits) {
        const auto cell = scale_rect(edit.glyph, scale);
        const auto icon_height = edit.icon_height * scale;
        if (!edit.label.empty()) {
            paint_keycap(pixels, width, cell, scale, icon_height, edit.label);
        } else if (edit.icon > 0 && edit.icon < kIconCount) {
            paint_prebuilt(pixels, width, cell, kPromptIcons[edit.icon], icon_height);
        } else {
            paint_gamecube(pixels, width, cell, scale, edit.button);
        }
        if (trace) std::fprintf(stderr, "[hd-prompts] %s scale=%d button=%d icon=%d label=%s\n",
                                source.hd_prompt_key, scale, edit.button, edit.icon, edit.label.c_str());
    }
    return true;
}

uint32_t prompt_apply(Texture& t, uint32_t sample) {
    int layout = find_layout(t);
    // All three recognized atlases contain interface glyphs. The menu button
    // bar draws its buttons separately from the labels, on the same text grid.
    if (layout >= 0) t.font = true;
    const auto keyboard=ssne::input_glyph_config();
    auto patches=ssne::find_input_glyphs(t.w,t.h,t.rgba);
    if (layout < 0 && patches.empty()) return 0;
    g_atlas_samples.insert(sample);
    int m = current_map();
    if(keyboard->enabled){
        if(layout>=0){
            // Known full atlas layout also includes the faint glyph outline.
            patches.erase(std::remove_if(patches.begin(),patches.end(),[](const auto& p){return p.button!=ssne::GLYPH_START;}),patches.end());
            for(unsigned i=0;i<7;++i){const auto& r=kLayouts[layout].slot[i];if(r.w)patches.push_back({gameplay_buttons[i],r.x,r.y,r.w,r.h});}
        }
        auto config=*keyboard;if(!m && config.separate_menu)config.buttons=config.menu_buttons;
        ssne::render_input_glyphs(t.w,t.h,t.rgba,patches,config);
        for (const auto& r : patches) {
            const auto& binding = config.buttons[r.button];
            const int icon = legacy_icon(binding.shape);
            remember_hd_prompt(t, r.button, {r.x, r.y, r.w, r.h}, icon,
                               layout >= 0 ? kLayouts[layout].icon_h : r.h,
                               icon ? std::string{} : binding.label);
        }
        return ((g_generation.load()+uint32_t(keyboard->revision))<<1 | uint32_t(m))+1;
    }
    if(layout<0)return 0;
    uint8_t map[7];
    uint32_t gen;
    bool active;
    ssne::HdPromptBindings overrides;
    {
        std::lock_guard<std::mutex> lk(g_mutex);
        memcpy(map, g_map[m], 7);
        overrides = g_hd_bindings[m];
        gen = generation();
        active = g_active.load();
    }
    const int icon_height = kLayouts[layout].icon_h;
    for (int s = 0; s < 7; s++) {
        const auto& r = kLayouts[layout].slot[s];
        if (!r.w) continue;
        if (map[s]) paint(t.rgba, t.w, r, map[s], icon_height);
        remember_hd_prompt(t, gameplay_buttons[s], {r.x, r.y, r.w, r.h}, map[s], icon_height,
                           std::move(overrides.labels[s]));
    }
    for (const auto& r : patches)
        if (r.button == ssne::GLYPH_START)
            remember_hd_prompt(t, r.button, {r.x, r.y, r.w, r.h}, overrides.start_icon, icon_height,
                               overrides.start_label);
    return active ? (gen << 1 | uint32_t(m)) + 1 : 0;
}

} // namespace ssne::gx

namespace ssne {
void set_button_prompts(const uint8_t menu[7], const uint8_t control[7],
                        const HdPromptBindings& menu_hd, const HdPromptBindings& control_hd) {
    using namespace gx;
    std::lock_guard<std::mutex> lk(g_mutex);
    if (!memcmp(g_map[0], menu, 7) && !memcmp(g_map[1], control, 7) &&
        g_hd_bindings[0] == menu_hd && g_hd_bindings[1] == control_hd) return;
    memcpy(g_map[0], menu, 7);
    memcpy(g_map[1], control, 7);
    g_hd_bindings[0] = menu_hd;
    g_hd_bindings[1] = control_hd;
    bool active = menu_hd.start_icon || control_hd.start_icon ||
                  !menu_hd.start_label.empty() || !control_hd.start_label.empty();
    for (int s = 0; s < 7; ++s)
        active |= menu[s] || control[s] || !menu_hd.labels[s].empty() || !control_hd.labels[s].empty();
    g_active = active;
    g_generation++;
}
} // namespace ssne

namespace ssne::gx {
bool prompt_candidate_size(int w, int h) { return (w == 512 && h == 256) || (w == 256 && h == 128); }
}

namespace ssne {
uint8_t prompt_key_glyph(const char* name) {
    if (!name) return 0;
    for (const auto& k : gx::kKeyGlyphs)
        if (!strcmp(k.name, name)) return k.glyph;
    return 0;
}
} // namespace ssne
