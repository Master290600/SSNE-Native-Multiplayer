#include "settings_menu.h"
#include "discord_presence.h"
#include "settings_menu_i18n.h"
#include "mod_menu.h"

#include "ssne/runtime.h"

#include <imgui.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <sstream>

namespace port {

namespace {

bool g_open = false;
bool g_rumble_test = false;
bool g_crosshair_reload = false;
bool g_exit_requested = false;  // "Exit game" button
int g_state_req_slot = 0;       // Save states tab: requested slot (0 = none)
bool g_state_req_save = false;
int g_select_tab = -1;  // tab to select on the next frame
int g_cheat_section = -1;
bool g_cheats_selected = false;
bool g_mod_level_at_pause = false;
struct Capture { bool active = false; bool pad = false; int action = 0; int slot = 0; bool multiplayer = false; } g_cap;
const char* g_capture_warning = nullptr;

const ImVec4 kDim(0.62f, 0.62f, 0.66f, 1), kAccent(1.0f, 0.76f, 0.22f, 1), kWarn(1.0f, 0.55f, 0.35f, 1);

// Hidden observation only: tests still feed the ordinary SDL/ImGui pointer path.
struct CrosshairUIWidget {std::string id;ImVec2 a,b,clip_a,clip_b;bool visible=false,enabled=false;};
std::vector<CrosshairUIWidget> g_crosshair_ui_widgets;
ImVec2 g_crosshair_ui_window_a{},g_crosshair_ui_window_b{},g_crosshair_ui_clip_a{},g_crosshair_ui_clip_b{};
bool trace_crosshair_ui() {
    static const bool enabled=[] {const auto hidden=std::getenv("SSNE_TEST_HIDDEN");return hidden&&std::strcmp(hidden,"1")==0&&std::getenv("SSNE_TEST_CROSSHAIR");}();
    return enabled;
}
void trace_crosshair_widget(const std::string& id,bool enabled=true) {
    if(!trace_crosshair_ui())return;const auto list=ImGui::GetWindowDrawList();
    g_crosshair_ui_widgets.push_back({id,ImGui::GetItemRectMin(),ImGui::GetItemRectMax(),list->GetClipRectMin(),list->GetClipRectMax(),ImGui::IsItemVisible(),enabled});
}
void trace_crosshair_reset() {
    if(!trace_crosshair_ui())return;g_crosshair_ui_widgets.clear();
    g_crosshair_ui_window_a=g_crosshair_ui_window_b=g_crosshair_ui_clip_a=g_crosshair_ui_clip_b={};
}
std::string trace_json_string(const std::string& value) {
    static constexpr char hex[]="0123456789abcdef";std::string out="\"";
    for(unsigned char c:value) {if(c=='\"'||c=='\\'){out+='\\';out+=char(c);}else if(c<32||c==127){out+="\\u00";out+=hex[c>>4];out+=hex[c&15];}else out+=char(c);}
    return out+'\"';
}
void write_crosshair_ui_trace(const Settings& settings, const MenuInfo& info) {
    if(!trace_crosshair_ui())return;static uint32_t last=0;static bool written=false;
    const auto now=SDL_GetTicks();if(written&&uint32_t(now-last)<25)return;last=now;written=true;
    std::ostringstream out;auto rect=[&](ImVec2 a,ImVec2 b){out<<'['<<a.x<<','<<a.y<<','<<b.x<<','<<b.y<<']';};
    out<<"{\"menu_open\":"<<(g_open?"true":"false")<<",\"frame\":"<<ImGui::GetFrameCount()<<",\"window\":";rect(g_crosshair_ui_window_a,g_crosshair_ui_window_b);
    out<<",\"clip\":";rect(g_crosshair_ui_clip_a,g_crosshair_ui_clip_b);
    const auto mods = ssne::mod_current_options();
    const bool client = info.network && !info.network_host;
    out<<",\"cheats\":{\"god\":"<<settings.cheat_invulnerable<<",\"ammo\":"<<settings.cheat_infinite_ammo<<",\"weapons\":"<<settings.cheat_all_weapons
       <<",\"fly\":"<<settings.cheat_fly<<",\"flying\":"<<ssne::cheat_flying()<<",\"speed\":"<<(client?info.host_speed_percent:settings.cheat_speed)
       <<",\"jump\":"<<(client?info.host_jump_percent:settings.cheat_jump)<<",\"rapid\":"<<mods.rapid_fire<<",\"no_spawns\":"<<mods.no_enemies
       <<",\"item_esp\":"<<mods.item_esp<<",\"aimbot\":"<<mods.aimbot<<"}";
    out<<",\"team_hud\":"<<(settings.team_hud?"true":"false")<<",\"capturing_mp\":"<<(g_cap.active && g_cap.multiplayer?"true":"false")
       <<",\"capture_action\":"<<(g_cap.active?g_cap.action:-1)<<",\"capture_slot\":"<<(g_cap.active?g_cap.slot:-1)
       <<",\"mp_conflict\":"<<trace_json_string(g_capture_warning?g_capture_warning:"")<<",\"multiplayer_bindings\":[";
    for(int a=0;a<MP_COUNT;++a){if(a)out<<',';out<<'[';for(int k=0;k<Settings::kMpSlots;++k){if(k)out<<',';out<<trace_json_string(bind_to_string(settings.multiplayer[a][k]));}out<<']';}out<<']';
    out<<",\"language\":"<<menu_ui::current_language<<",\"language_preference\":"<<settings.game_language<<",\"enabled\":"<<(settings.crosshair_enabled?"true":"false")<<",\"file\":"<<trace_json_string(settings.crosshair_file)<<",\"size\":"<<settings.crosshair_size<<",\"opacity\":"<<settings.crosshair_opacity<<",\"native_color\":"<<(settings.crosshair_native_color?"true":"false")<<",\"widgets\":[";
    bool comma=false;for(const auto& w:g_crosshair_ui_widgets){if(comma)out<<',';comma=true;out<<"{\"id\":"<<trace_json_string(w.id)<<",\"rect\":";rect(w.a,w.b);out<<",\"clip\":";rect(w.clip_a,w.clip_b);out<<",\"visible\":"<<(w.visible?"true":"false")<<",\"enabled\":"<<(w.enabled?"true":"false")<<'}';}out<<"]}";
    std::ofstream file("crosshair-ui-state.json.pending",std::ios::binary|std::ios::trunc);file<<out.str();file.close();
    if(file){std::remove("crosshair-ui-state.json");std::rename("crosshair-ui-state.json.pending","crosshair-ui-state.json");}
}

bool assign(Settings& s, const Bind& b) {
    if(g_cap.multiplayer){
        switch(multiplayer_bind_conflict(s,g_cap.action,g_cap.slot,b)){
        case MultiplayerBindConflict::Unsupported:g_capture_warning="Choose a keyboard key or mouse button. The wheel and gamepad are not supported here.";return false;
        case MultiplayerBindConflict::Reserved:g_capture_warning="This key is reserved for menus or system shortcuts.";return false;
        case MultiplayerBindConflict::Gameplay:g_capture_warning="This input is already assigned to a gameplay control. Clear it there first.";return false;
        case MultiplayerBindConflict::Multiplayer:g_capture_warning="This input is already assigned to another multiplayer shortcut. Clear it there first.";return false;
        default:break;
        }
        if(!assign_multiplayer_bind(s,g_cap.action,g_cap.slot,b))return false;
    }else if (!g_cap.pad) {
        if (g_cap.action == ACT_HAND_GRENADE && b.type == Bind::KEY && !valid_multiplayer_bind(b)) {
            g_capture_warning = "This key is reserved for menus or system shortcuts.";
            return false;
        }
        if(multiplayer_bind_in_use(s,b)){g_capture_warning="This input is already assigned to another multiplayer shortcut. Clear it there first.";return false;}
        // One key per control: drop the key from any other control it was bound to.
        for (int a = 0; a < ACT_COUNT; a++)
            for (int k = 0; k < Settings::kKbSlots; k++)
                if (s.kb[a][k] == b && !(a == g_cap.action && k == g_cap.slot)) s.kb[a][k] = Bind{};
        s.kb[g_cap.action][g_cap.slot] = b;
    } else {
        for (int a = kFirstButtonAction; a < ACT_COUNT; a++)
            if (s.pad[a] == b && a != g_cap.action) s.pad[a] = Bind{};
        s.pad[g_cap.action] = b;
    }
    g_cap.active = false;
    g_capture_warning=nullptr;return true;
}

void help(const char* text) {
    ImGui::SameLine();
    menu_ui::TextDisabled("(?)");
    if (ImGui::IsItemHovered()) menu_ui::SetTooltip("%s", menu_ui::text(text));
}

bool slider_pct(const char* label, float& v, float lo, float hi) {
    int pct = int(v * 100.f + 0.5f);
    bool ch = menu_ui::SliderInt(label, &pct, int(lo * 100), int(hi * 100), "%d%%");
    if (ch) v = float(pct) / 100.f;
    return ch;
}

bool bind_button(const Bind& b, bool pad, int action, int slot, bool multiplayer=false) {
    bool waiting = g_cap.active && g_cap.pad == pad && g_cap.action == action && g_cap.slot == slot && g_cap.multiplayer==multiplayer;
    std::string label = waiting ? std::string(pad ? "press a pad button..." : multiplayer?"press a key or mouse button...":"press a key, mouse button or wheel...") : bind_name(b);
    label += "##" + std::to_string(pad) + "_" + std::to_string(action) + "_" + std::to_string(slot)+(multiplayer?"_mp":"");
    if (waiting) ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.55f, 0.35f, 0.05f, 1));
    bool clicked = menu_ui::Button(label.c_str(), ImVec2(-1, 0));
    if (waiting) ImGui::PopStyleColor();
    if (clicked) {g_cap = {true, pad, action, slot, multiplayer};g_capture_warning=nullptr;}
    // Right click clears the binding.
    if(ImGui::IsItemHovered() && ImGui::IsMouseClicked(ImGuiMouseButton_Right)){g_cap.active=false;g_capture_warning=nullptr;return true;}
    return false;
}

bool hitmarker_color(const char* label, uint32_t& rgb) {
    float color[3] = {
        float((rgb >> 16) & 0xff) / 255.f,
        float((rgb >> 8) & 0xff) / 255.f,
        float(rgb & 0xff) / 255.f
    };
    if (!ImGui::ColorEdit3(menu_ui::label(label).c_str(), color,
                           ImGuiColorEditFlags_NoInputs | ImGuiColorEditFlags_NoOptions)) return false;
    const auto channel = [](float value) { return uint32_t(std::clamp(value, 0.f, 1.f) * 255.f + .5f); };
    rgb = (channel(color[0]) << 16) | (channel(color[1]) << 8) | channel(color[2]);
    return true;
}

bool crosshair_controls(Settings& s,const MenuInfo& info) {
    // The entire F12 menu follows the selected display language.
    bool changed=false;
    if(trace_crosshair_ui()){const auto list=ImGui::GetWindowDrawList();g_crosshair_ui_clip_a=list->GetClipRectMin();g_crosshair_ui_clip_b=list->GetClipRectMax();}
    menu_ui::SeparatorText("Crosshair");
    changed|=menu_ui::Checkbox("Use custom PNG###crosshair_enabled",&s.crosshair_enabled);trace_crosshair_widget("enabled");
    const char* current=s.crosshair_file.empty()?"Choose a PNG":s.crosshair_file.c_str();
    ImGui::SetNextItemWidth(280);
    if(menu_ui::BeginCombo("Texture###crosshair_file",current)) {
        size_t file_index=0;
        for(const auto& file:info.crosshair_files) {
            const bool selected=s.crosshair_file==file;
            ImGui::PushID(file.c_str());const auto label_pos=ImGui::GetCursorScreenPos();
            const bool picked=menu_ui::Selectable("##crosshair_entry",selected,ImGuiSelectableFlags_None,ImVec2(0,ImGui::GetTextLineHeight()));
            trace_crosshair_widget("file_"+std::to_string(file_index++));
            // Filenames are literal text: embedded ##/### never change their label or ID.
            ImGui::GetWindowDrawList()->AddText(label_pos,ImGui::GetColorU32(ImGuiCol_Text),file.c_str());
            if(picked) {s.crosshair_file=file;s.crosshair_enabled=true;changed=true;}
            if(selected)ImGui::SetItemDefaultFocus();ImGui::PopID();
        }
        if(info.crosshair_files.empty())menu_ui::TextDisabled("%s",menu_ui::text("No PNG files found"));
        ImGui::EndCombo();
    }
    trace_crosshair_widget("file");
    ImGui::SameLine();
    if(menu_ui::Button("Refresh###crosshair_reload"))g_crosshair_reload=true;trace_crosshair_widget("reload");
    if(!info.crosshair_directory.empty()) {
        ImGui::PushStyleColor(ImGuiCol_Text,kDim);
        menu_ui::TextWrapped("%s %s",menu_ui::text("PNG folder:"),info.crosshair_directory.c_str());
        ImGui::PopStyleColor();
    }
    ImGui::PushStyleColor(ImGuiCol_Text,kDim);
    menu_ui::TextWrapped("%s",menu_ui::text("Copy transparent PNGs into this folder, then refresh. Changes are local to this player."));
    ImGui::PopStyleColor();
    ImGui::BeginDisabled(!s.crosshair_enabled);
    ImGui::SetNextItemWidth(280);
    changed|=menu_ui::SliderInt("Size###crosshair_size",&s.crosshair_size,8,256,"%d");trace_crosshair_widget("size",s.crosshair_enabled);
    help("32 keeps the original size; scales with the current weapon/player view.");
    ImGui::SetNextItemWidth(280);
    changed|=menu_ui::SliderInt("Opacity###crosshair_opacity",&s.crosshair_opacity,1,100,"%d%%");trace_crosshair_widget("opacity",s.crosshair_enabled);
    changed|=menu_ui::Checkbox("Use original color###crosshair_native_color",&s.crosshair_native_color);trace_crosshair_widget("native",s.crosshair_enabled);
    help("Apply the original health/target color to the PNG. Disable to keep the PNG colors.");
    ImGui::EndDisabled();
    if(info.crosshair_preview_tex&&info.crosshair_preview_w>0&&info.crosshair_preview_h>0) {
        menu_ui::TextColored(kDim,"%s",menu_ui::text("Preview"));
        const float max_size=80.f,scale=max_size/std::max(info.crosshair_preview_w,info.crosshair_preview_h);
        const ImVec2 size(info.crosshair_preview_w*scale,info.crosshair_preview_h*scale);
        ImGui::Image((ImTextureID)(intptr_t)info.crosshair_preview_tex,size,ImVec2(info.crosshair_preview_u0,info.crosshair_preview_v0),ImVec2(info.crosshair_preview_u1,info.crosshair_preview_v1),ImVec4(1,1,1,s.crosshair_opacity/100.f),ImVec4(.3f,.3f,.3f,1));
    }
    if(s.crosshair_enabled&&s.crosshair_file.empty())menu_ui::TextColored(kWarn,"%s",menu_ui::text("Choose a PNG; the original is used until then."));
    if(s.crosshair_enabled&&!info.crosshair_error.empty()) {
        ImGui::PushStyleColor(ImGuiCol_Text,kWarn);
        menu_ui::TextWrapped("%s %s",menu_ui::text("The original crosshair remains active:"),menu_ui::message(info.crosshair_error).c_str());
        ImGui::PopStyleColor();
    }
    if(menu_ui::Button("Use original crosshair###crosshair_original")) {s.crosshair_enabled=false;s.crosshair_native_color=true;changed=true;}trace_crosshair_widget("original");
    menu_ui::SeparatorText("Hit feedback");
    changed |= menu_ui::Checkbox("Show hit markers", &s.hitmarker_enabled);
    trace_crosshair_widget("hitmarker_enabled");
    changed |= menu_ui::Checkbox("Damage Numbers", &s.damage_numbers);
    trace_crosshair_widget("damage_numbers");
    changed |= menu_ui::Checkbox("Kill Feed", &s.kill_feed);
    trace_crosshair_widget("kill_feed");
    ImGui::BeginDisabled(!s.hitmarker_enabled);
    changed |= hitmarker_color("Hit color", s.hitmarker_hit_rgb);
    trace_crosshair_widget("hitmarker_hit_rgb", s.hitmarker_enabled);
    ImGui::SameLine();
    changed |= hitmarker_color("Kill color", s.hitmarker_kill_rgb);
    trace_crosshair_widget("hitmarker_kill_rgb", s.hitmarker_enabled);
    ImGui::SetNextItemWidth(280);
    changed |= menu_ui::SliderInt("Size###hitmarker_size", &s.hitmarker_size, Settings::kMinHitmarkerSize,
                                  Settings::kMaxHitmarkerSize, "%d%%", ImGuiSliderFlags_AlwaysClamp);
    trace_crosshair_widget("hitmarker_size", s.hitmarker_enabled);
    ImGui::SetNextItemWidth(280);
    changed |= menu_ui::SliderInt("Opacity###hitmarker_opacity", &s.hitmarker_opacity, 0, 100,
                                  "%d%%", ImGuiSliderFlags_AlwaysClamp);
    trace_crosshair_widget("hitmarker_opacity", s.hitmarker_enabled);
    ImGui::EndDisabled();
    return changed;
}

bool tab_hd(Settings& s, const MenuInfo& info) {
    bool changed = false;
    ImGui::BeginDisabled(!info.hd_pack_available || !info.gpu_active);
    changed |= menu_ui::Checkbox("HD textures", &s.hd_textures);
    trace_crosshair_widget("hd_textures", info.hd_pack_available && info.gpu_active);
    ImGui::EndDisabled();
    ImGui::BeginDisabled(!info.hd_model_choices_available);
    changed |= menu_ui::Checkbox("HD weapon models", &s.hd_weapon_models);
    trace_crosshair_widget("hd_weapon_models", info.hd_model_choices_available);
    changed |= menu_ui::Checkbox("HD hands", &s.hd_hands);
    trace_crosshair_widget("hd_hands", info.hd_model_choices_available);
    ImGui::EndDisabled();

    if (!info.hd_pack_available) {
        menu_ui::TextWrapped("Install the optional HD pack in the launcher.");
    } else {
        if (!info.gpu_active)
            menu_ui::TextWrapped("HD textures require the GPU renderer.");
        if (!info.hd_model_choices_available) {
            menu_ui::TextWrapped("Install the updated HD model pack in the launcher for separate model options.");
        } else if (s.hd_weapon_models != info.hd_weapon_models_active || s.hd_hands != info.hd_hands_active) {
            menu_ui::TextColored(kWarn, "Restart the game to apply changes to weapons and hands.");
        } else {
            menu_ui::TextWrapped("Texture changes apply immediately. Model changes apply after restarting the game.");
        }
    }
    return changed;
}

bool tab_graphics(Settings& s, const MenuInfo& info) {
    bool ch = false;
    struct RendererChoice { const char* value; const char* label; };
    static constexpr RendererChoice renderers[] = {
        {"gpu", "GPU (OpenGL 3.3)"},
#ifdef SSNE_NATIVE_VULKAN
        {"vulkan-native", "Vulkan"},
#endif
#ifdef _WIN32
        {"zink", "Mesa Zink (OpenGL over Vulkan)"},
#endif
        {"software", "Software (CPU)"},
    };
    const char* preview=renderers[0].label;
    for(const auto& option:renderers)if(s.renderer==option.value)preview=option.label;
    ImGui::SetNextItemWidth(260);
    if(menu_ui::BeginCombo("Renderer",preview)){
        for(const auto& option:renderers){
            const bool selected=s.renderer==option.value;
            if(menu_ui::Selectable(option.label,selected)){s.renderer=option.value;ch=true;}
            if(trace_crosshair_ui())trace_crosshair_widget(std::string("renderer_")+option.value);
            if(selected)ImGui::SetItemDefaultFocus();
        }
        ImGui::EndCombo();
    }
    trace_crosshair_widget("renderer");
    const char* active=info.native_vulkan_active ? "vulkan-native" : info.gpu_active ? (info.zink_active?"zink":"gpu") : "software";
    if(s.renderer!=active)menu_ui::TextColored(kWarn,"Takes effect the next time you start the game.");
    if(info.gpu_active)menu_ui::TextColored(kDim,"Running: %s",info.renderer_info.c_str());
    else menu_ui::TextColored(kDim,"Running: software renderer");
    menu_ui::SeparatorText("Presets");
    {
        static const char* kNames[] = {"Low", "Medium", "High", "Ultra"};
        static const char* kHelp[] = {
            "Original GameCube resolution, no anti-aliasing: for integrated graphics and older PCs.",
            "Automatic resolution, FXAA, 4x texture filtering: a good start for most PCs.",
            "Automatic resolution, MSAA 4x, 16x texture filtering.",
            "Supersampling (twice the resolution, scaled down) and 16x texture filtering: for fast graphics cards."};
        ImGui::BeginDisabled(!info.gpu_active);
        for (int i = 0; i < 4; i++) {
            if (i) ImGui::SameLine();
            if (menu_ui::Button(kNames[i], ImVec2(90, 0))) { s.graphics_preset(i); ch = true; }
            if (ImGui::IsItemHovered()) menu_ui::SetTooltip("%s", menu_ui::text(kHelp[i]));
        }
        ImGui::EndDisabled();
        ImGui::SameLine();
        menu_ui::TextColored(kDim, "  (resolution, anti-aliasing, filtering)");
    }
    menu_ui::SeparatorText("Display");
    ch |= menu_ui::Checkbox("Fullscreen  (F11 / Alt+Enter)", &s.fullscreen);
    if (info.displays.size() > 1) {
        std::string cur = s.display < 0 || s.display >= int(info.displays.size()) ? "Where the window is"
                        : std::to_string(s.display + 1) + ": " + info.displays[size_t(s.display)];
        ImGui::SetNextItemWidth(300);
        if (menu_ui::BeginCombo("Monitor", cur.c_str())) {
            if (menu_ui::Selectable("Where the window is", s.display < 0)) { s.display = -1; ch = true; }
            for (size_t i = 0; i < info.displays.size(); i++) {
                std::string name = std::to_string(i + 1) + ": " + info.displays[i];
                if (menu_ui::Selectable(name.c_str(), s.display == int(i))) { s.display = int(i); ch = true; }
            }
            ImGui::EndCombo();
        }
        help("The screen used for fullscreen (and where the window opens).");
    }
    ch |= menu_ui::Checkbox("Vertical sync", &s.vsync);
    help("Matches your monitor's refresh rate to prevent tearing.");
    {
        ImGui::SetNextItemWidth(300);
        ch |= menu_ui::Combo("Info bar at the top  (Shift+F1)", &s.top_bar, "Hidden\0Frame rate only\0Full (frame rate, key hints)\0");
        help("The small bar in the top-left corner. Shift+F1 cycles through the three.");
    }
    ch |= menu_ui::Checkbox("Show shader preparation", &s.shader_notice);
    help("When shaders have to be compiled (the first start, or after a graphics driver update), a small box in the\n"
         "bottom-right corner shows the progress. The frame rate can dip until it's done.");

    menu_ui::SeparatorText("Frame rate");
    static const int kFps[] = {60, 120, 144, 165, 240, 0};
    static const char* kFpsNames[] = {"60 (original)", "120", "144", "165", "240", "Unlimited"};
    int cur = 0;
    for (int i = 0; i < 6; i++) if (kFps[i] == s.fps_limit) cur = i;
    ImGui::SetNextItemWidth(260);
    if (menu_ui::Combo("Frame rate limit  (F10)", &cur, kFpsNames, 6)) { s.fps_limit = kFps[cur]; ch = true; }
    help("The selected frame rate applies on foot and in vehicles.\n"
         "Menus, the pause screen and cutscenes run at up to 60 fps.\n"
         "Unlimited is still capped by your monitor when vertical sync is on.");
    ImGui::BeginDisabled(info.network);
    ch |= menu_ui::Checkbox("Sync game to display", &s.sync_display);
    help("With vertical sync on, the 60 fps limit and a 60 Hz display, the game advances exactly once per display "
         "refresh instead of on its own 59.94 Hz clock, which otherwise drifts against the display and shows a "
         "frame twice every few seconds (a small stutter).");
    if (s.sync_display) {
        ImGui::SameLine();
        menu_ui::TextColored(kDim, info.display_synced ? "(active)" : "(inactive: needs vsync, 60 fps and a ~60 Hz display)");
    }
    ImGui::EndDisabled();
    if(info.network) menu_ui::TextColored(kDim,"The cooperative host paces the game; each PC renders locally.");

    menu_ui::SeparatorText("Image");
    static const char* kAspect[] = {"4:3 (original)", "16:9", "21:9", "Automatic (window shape)"};
    ImGui::SetNextItemWidth(260);
    ch |= menu_ui::Combo("Aspect ratio  (F8)", &s.aspect, kAspect, 4);
    help("Use the selected aspect ratio for gameplay, intros and loading screens.\n"
         "Automatic matches the window or screen (16:10, 3440x1440 and other shapes, up to 32:9).");
    if (s.aspect > 0) {
        ch |= menu_ui::Checkbox("HUD at the screen edges", &s.hud_edges);
        help("Widescreen gameplay: health, ammo and the weapon bar sit at the edges of the screen, like in a widescreen\n"
             "game. Off: the HUD keeps the GameCube's 4:3 layout in the middle of the screen.");
    }
    ch |= menu_ui::Checkbox("Fill the sides of 4:3 screens", &s.side_fill);
    help("On a wider display, fill the sides of a 4:3 image with a blurred copy (GPU renderer).");
    {
        float hfov = 2.f * std::atan(std::tan(0.5f * float(s.fov) * 0.017453292f) * 1.4286f * ssne::widescreen()) / 0.017453292f;
        char ffmt[64];
        snprintf(ffmt, sizeof(ffmt), menu_ui::text(s.fov == 63 ? "%%d deg (original)  - %.0f horizontal" : "%%d deg  - %.0f horizontal"), hfov);
        ImGui::SetNextItemWidth(260);
        ch |= menu_ui::SliderInt("Field of view", &s.fov, 45, 110, ffmt);
        help("Vertical field of view in gameplay (the game uses 63). The horizontal value depends on the aspect ratio.\n"
             "Your weapon, menus and cutscene framing are not affected. Right-click to reset.");
        if (ImGui::IsItemHovered() && ImGui::IsMouseClicked(ImGuiMouseButton_Right)) { s.fov = 63; ch = true; }
    }
    ImGui::BeginDisabled(!info.gpu_active);
    {
        ImGui::SetNextItemWidth(260);
        const char* format=s.wide_angle_comfort==0?menu_ui::text("Off"):"%d%%";
        ch |= menu_ui::SliderInt("Wide-angle comfort", &s.wide_angle_comfort, 0, 100, format);
        if (ImGui::IsItemHovered() && ImGui::IsMouseClicked(ImGuiMouseButton_Right)) {
            s.wide_angle_comfort=0;
            ch=true;
        }
        help("Makes the middle of the scene larger while keeping the same horizontal coverage.\n"
             "Curves some horizontal lines and crops the top and bottom near the center. GPU renderer. Right-click to reset.");
    }
    {
        static const char* kAaIds[] = {"off", "fxaa", "msaa2", "msaa4", "msaa8", "ssaa"};
        static const char* kAaNames[] = {"Off", "FXAA (fast, any GPU)", "MSAA 2x", "MSAA 4x", "MSAA 8x",
                                         "Supersampling (2x resolution)"};
        int aa = 0;
        for (int i = 0; i < 6; i++) if (s.antialiasing == kAaIds[i]) aa = i;
        ImGui::SetNextItemWidth(260);
        if (menu_ui::Combo("Anti-aliasing", &aa, kAaNames, 6)) { s.antialiasing = kAaIds[aa]; ch = true; }
        help("Smooths jagged edges.\n"
             "FXAA: a quick filter over the finished image; almost free, slightly softer.\n"
             "MSAA: smooths the edges of 3D geometry while it is drawn; sharp, costs more GPU time the higher it goes.\n"
             "Supersampling: renders at twice the resolution (automatic resolution) and scales it down; best quality, "
             "most GPU time (automatic resolution still lowers it if the GPU can't keep up).");
        if (aa >= 2 && aa <= 4 && info.gpu_active) {
            int want = 1 << (aa - 1);
            if (info.msaa_active < want)
                menu_ui::TextColored(kWarn, "Your GPU allows MSAA %dx at most here.", info.msaa_active);
        }
        if (aa == 5 && s.scale > 0) menu_ui::TextColored(kWarn, "Supersampling needs Automatic or Native resolution (below).");
    }
    {
        static const char* kAfNames[] = {"Off (original)", "2x", "4x", "8x", "16x"};
        int af = 0;
        while (af < 4 && (2 << af) <= s.anisotropy) af++;
        ImGui::SetNextItemWidth(260);
        if (menu_ui::Combo("Anisotropic filtering", &af, kAfNames, 5)) { s.anisotropy = 1 << af; ch = true; }
        help("Keeps floor, wall and road textures sharp when seen at a steep angle or far away, instead of\n"
             "blurring them. Only 3D surface textures are affected; menus and text stay as they were.\n"
             "Costs very little on most GPUs; 16x is the sharpest.");
        if (af > 0 && info.gpu_active && info.aniso_active < s.anisotropy)
            menu_ui::TextColored(kWarn, "Your GPU allows %dx at most.", info.aniso_active);
    }
    {
        static const char* kRes[] = {"Automatic", "Native (screen / window resolution)", "1x  (640x448)", "2x  (1280x896)",
                                      "3x  (1920x1344)", "4x  (2560x1792)", "5x  (3200x2240)", "6x  (3840x2688)",
                                      "7x  (4480x3136)", "8x  (5120x3584)"};
        int sel = s.scale == 0 ? 0 : s.scale < 0 ? 1 : s.scale + 1;
        ImGui::SetNextItemWidth(320);
        if (menu_ui::Combo("Internal resolution  (F6/F7)", &sel, kRes, IM_ARRAYSIZE(kRes))) {
            s.scale = sel == 0 ? 0 : sel == 1 ? -1 : sel - 1;
            ch = true;
        }
        help("Automatic: fits your window and lowers the resolution while your GPU can't keep up.\n"
             "Native: renders at exactly the size the game is shown at (e.g. 1920x1080 in widescreen gameplay on a\n"
             "1080p screen) - the sharpest image without scaling; GPU cost between 2x and 3x on a 1080p screen.\n"
             "1x-8x: multiples of the GameCube's 640x448 (scaled to your window).");
        if (info.out_w > 0 && info.out_h > 0) {
            if (s.scale < 0 && info.native_h > 0)
                menu_ui::TextColored(kDim, "Now rendering at %dx%d", info.out_w, info.out_h);
            else if (info.current_scale > 0)
                menu_ui::TextColored(kDim, "Now rendering at %dx (%dx%d)", info.current_scale, info.out_w, info.out_h);
        }
        if (info.gpu_ms > 0) {
            if (s.scale == 0) { ImGui::SameLine(); menu_ui::TextColored(kDim, " -  GPU %.1f ms per frame", info.gpu_ms); }
            else menu_ui::TextColored(info.gpu_ms > 14.f ? kWarn : kDim, "GPU %.1f ms per frame%s", info.gpu_ms,
                                    info.gpu_ms > 14.f ? menu_ui::text(" - too slow for 60 fps, try a lower resolution") : "");
        }
    }
    ImGui::EndDisabled();

    ch|=crosshair_controls(s,info);

    ImGui::Spacing();
    if (menu_ui::Button("Reset graphics to defaults")) { s.reset_graphics(); ch = true; }
    return ch;
}

bool tab_hotkeys(Settings& s) {
    bool changed=false;
    ImGui::PushTextWrapPos(0.f);
    menu_ui::SeparatorText("Multiplayer shortcuts");
    menu_ui::TextColored(kDim,"Click a slot, then press a key or mouse button. Right-click clears. Esc cancels.");
    menu_ui::TextColored(kDim,"AFK has no default shortcut. Assign one to let a companion play your character, or to take control again.");
    if(ImGui::BeginTable("##mp_keys",1+Settings::kMpSlots,ImGuiTableFlags_RowBg|ImGuiTableFlags_BordersInnerV|ImGuiTableFlags_SizingStretchProp)){
        menu_ui::TableSetupColumn("Action",ImGuiTableColumnFlags_WidthStretch,1.4f);
        menu_ui::TableSetupColumn("Primary");menu_ui::TableSetupColumn("Secondary");ImGui::TableHeadersRow();
        for(int a=0;a<MP_COUNT;++a){
            ImGui::TableNextRow();ImGui::TableSetColumnIndex(0);ImGui::AlignTextToFramePadding();menu_ui::TextUnformatted(multiplayer_action_name(a));
            for(int k=0;k<Settings::kMpSlots;++k){ImGui::TableSetColumnIndex(k+1);
                if(bind_button(s.multiplayer[a][k],false,a,k,true)){s.multiplayer[a][k]={};changed=true;}
                trace_crosshair_widget(std::string("mp_")+multiplayer_action_id(a)+"_"+std::to_string(k));
            }
        }
        ImGui::EndTable();
    }
    if(menu_ui::Button("Reset multiplayer shortcuts")){s.reset_multiplayer();g_cap.active=false;g_capture_warning=nullptr;changed=true;
        if(s.multiplayer[MP_CHAT][0].type==Bind::NONE || s.multiplayer[MP_PING][1].type==Bind::NONE || s.multiplayer[MP_ROSTER][0].type==Bind::NONE)
            g_capture_warning="Some multiplayer defaults conflict with your gameplay bindings and remain unbound.";
    }trace_crosshair_widget("mp_reset");
    menu_ui::SeparatorText("System shortcuts");
    menu_ui::TextColored(kDim, "Keys that work any time in the game window (not rebindable).");
    ImGui::Spacing();
    static const char* keys[][2] = {
        {"F12  /  pad Back", "Settings menu (Esc closes it)"},
        {"Insert", "Open or close the Cheats tab"},
        {"F1", "Log and statistics window"},
        {"Shift+F1", "Info bar at the top: full / frame rate only / hidden"},
        {"F2", "Release the mouse (click the game to capture it again)"},
        {"F3", "Mute / unmute"},
        {"F5", "Save state (selected slot, see F12 > Save states)"},
        {"F9", "Load state (selected slot)"},
        {"Shift+F5", "Next save state slot (1-5)"},
        {"F4  /  Shift+F4", "Volume down / up (10% steps)"},
        {"F6  /  F7", "Internal resolution down / up (GPU renderer; turns off automatic resolution)"},
        {"F8", "Aspect ratio: 16:9 / 21:9 / automatic / 4:3"},
        {"Shift+F9", "Capture the next frame to the debug folder (GPU renderer, for bug reports)"},
        {"Print Screen  /  Shift+F12", "Screenshot (PNG in the Screenshots folder)"},
        {"F10", "Frame rate limit: 60 / 120 / 144 / unlimited"},
        {"F11  /  Alt+Enter", "Fullscreen"},
    };
    if (ImGui::BeginTable("##keys", 2, ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerV)) {
        menu_ui::TableSetupColumn("Key", ImGuiTableColumnFlags_WidthFixed, 170);
        menu_ui::TableSetupColumn("Action");
        for (auto& k : keys) {
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            menu_ui::TextColored(kAccent, "%s", menu_ui::text(k[0]));
            ImGui::TableNextColumn();
            menu_ui::TextUnformatted(k[1]);
        }
        ImGui::EndTable();
    }
    ImGui::PopTextWrapPos();
    return changed;
}

bool tab_audio(Settings& s) {
    bool ch = false;
    ImGui::SetNextItemWidth(300);
    ch |= menu_ui::SliderInt("Volume  (F4 / Shift+F4)", &s.volume, 0, 200, "%d%%");
    ImGui::SetNextItemWidth(300);
    ch |= menu_ui::SliderInt("Music and videos", &s.music_volume, 0, 100, "%d%%");
    help("The soundtrack and the sound of the cutscene videos (on top of the volume above).");
    ImGui::SetNextItemWidth(300);
    ch |= menu_ui::SliderInt("Sound effects", &s.sfx_volume, 0, 100, "%d%%");
    help("Weapons, enemies, pickups, menu sounds (on top of the volume above).");
    ch |= menu_ui::Checkbox("Mute  (F3)", &s.muted);
    menu_ui::SeparatorText("Quality");
    int q = s.audio_hq ? 1 : 0;
    ImGui::SetNextItemWidth(300);
    if (menu_ui::Combo("Resampling", &q, "Original (linear, as on GameCube)\0High quality (band-limited)\0")) {
        s.audio_hq = q == 1;
        ch = true;
    }
    menu_ui::TextColored(kDim, "The music is 44.1 kHz and the GameCube converts it to 32 kHz with linear interpolation,\n"
                             "which dulls the treble and adds aliasing. High quality uses a 64-tap filter instead.");
    ImGui::Spacing();
    if (menu_ui::Button("Reset audio to defaults")) { s.reset_audio(); ch = true; }
    return ch;
}

bool tab_keyboard(Settings& s) {
    ImGui::PushTextWrapPos(0.f);
    bool ch = false;
    menu_ui::TextColored(kDim, "Click a slot, then press a key, mouse button or wheel. Right-click clears. Esc cancels.");
    menu_ui::SeparatorText("Mouse");
    ch |= menu_ui::Checkbox("Mouse look  (click the game to capture the mouse, F2 releases it)", &s.mouse_look);
    ImGui::BeginDisabled(!s.mouse_look);
    ch |= menu_ui::Checkbox("Direct mouse aim", &s.mouse_aim);
    help("On: the mouse turns the view directly, 1:1 like a PC shooter (no acceleration, same at any frame rate).\n"
         "Off: the mouse moves the GameCube C-stick, like the original controls.");
    ImGui::EndDisabled();
    ImGui::SetNextItemWidth(300);
    ch |= slider_pct("Mouse sensitivity", s.mouse_sens, 0.1f, 5.0f);
    ch |= menu_ui::Checkbox("Invert mouse Y", &s.mouse_invert_y);
    menu_ui::SeparatorText("Bindings");
    if (ImGui::BeginTable("##kb", 1 + Settings::kKbSlots, ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_SizingStretchProp)) {
        menu_ui::TableSetupColumn("GameCube control", ImGuiTableColumnFlags_WidthStretch, 1.4f);
        menu_ui::TableSetupColumn("Primary", ImGuiTableColumnFlags_WidthStretch, 1.0f);
        menu_ui::TableSetupColumn("Secondary", ImGuiTableColumnFlags_WidthStretch, 1.0f);
        menu_ui::TableSetupColumn("Third", ImGuiTableColumnFlags_WidthStretch, 1.0f);
        ImGui::TableHeadersRow();
        for (int row = 0; row < ACT_COUNT; row++) {
            const int a = row < 2 ? ACT_HAND_GRENADE + row : row - 2;
            ImGui::TableNextRow();
            ImGui::TableSetColumnIndex(0);
            ImGui::AlignTextToFramePadding();
            menu_ui::TextUnformatted(action_name(a));
            for (int k = 0; k < Settings::kKbSlots; k++) {
                ImGui::TableSetColumnIndex(1 + k);
                if (bind_button(s.kb[a][k], false, a, k)) { s.kb[a][k] = Bind{}; ch = true; }
                if (a == ACT_HAND_GRENADE && trace_crosshair_ui())
                    trace_crosshair_widget("hand_grenade_key_" + std::to_string(k));
            }
        }
        ImGui::EndTable();
    }
    ImGui::Spacing();
    if (menu_ui::Button("Reset keyboard & mouse to defaults")) {
        Bind previous[MP_COUNT][Settings::kMpSlots];for(int a=0;a<MP_COUNT;++a)for(int k=0;k<Settings::kMpSlots;++k)previous[a][k]=s.multiplayer[a][k];
        s.reset_keyboard();g_cap.active=false;g_capture_warning=nullptr;
        for(int a=0;a<MP_COUNT;++a)for(int k=0;k<Settings::kMpSlots;++k)if(!(previous[a][k]==s.multiplayer[a][k]))
            g_capture_warning="Conflicting multiplayer shortcuts were cleared to keep the reset gameplay controls available.";
        ch = true;
    }
    ImGui::PopTextWrapPos();
    return ch;
}

bool tab_players(Settings& s, const MenuInfo& info) {
    ImGui::PushTextWrapPos(0.f);
    bool ch = false;
#ifdef _WIN32
    ch|=menu_ui::Checkbox("Discord Rich Presence###discord_presence",&s.discord_presence);
    trace_crosshair_widget("discord_presence");
    help("Show the game and elapsed time on Discord. Requires the desktop app and activity sharing.");
    if(s.discord_presence) {
        const auto state=discord::status.load();
        const char* message=state==discord::Status::active ? "Connected to Discord" :
            state==discord::Status::unconfigured ? "Discord application ID missing" :
            state==discord::Status::rejected ? "Discord rejected the activity" : "Waiting for Discord";
        menu_ui::TextColored(state==discord::Status::rejected || state==discord::Status::unconfigured ? kWarn : kDim,"%s",menu_ui::text(message));
    }
#endif
    if(info.network) menu_ui::TextWrapped("This PC controls one online player. Network coop supports up to eight players, versus up to four. Enabled controllers and keyboard/mouse control your own player.");
    ch|=menu_ui::Checkbox("Compact team HUD###team_hud",&s.team_hud);trace_crosshair_widget("team_hud");
    help("Show teammates' health, armor and distance during cooperative play. This changes only your screen.");
    menu_ui::TextWrapped("Multiplayer shortcuts can be changed in Hotkeys. Hold the player list shortcut to see names, health, status and ping.");
    if(info.bot_controls)info.bot_controls();
    menu_ui::TextColored(kDim, "Split screen for 2-4 players: in the game choose MultiPlayer, then every player presses A to join.");
    menu_ui::TextColored(kDim, "Co-operative is for 2 players; Deathmatch, Hold the Flag and Pass the Bomb for up to 4.");
    menu_ui::SeparatorText("Who plays which player");
    static const char* kPlayers[] = {"Player 1", "Player 2", "Player 3", "Player 4"};
    int kp = s.kbm_player - 1;
    ImGui::SetNextItemWidth(200);
    if (menu_ui::Combo("Keyboard & mouse", &kp, kPlayers, 4)) { s.kbm_player = kp + 1; ch = true; }
    help("Mouse aim and the number keys for weapons go to this player.");
    static const char* kPadChoices[] = {"Not used", "Player 1", "Player 2", "Player 3", "Player 4"};
    for (int i = 0; i < Settings::kPadSlots; i++) {
        char label[32];
        snprintf(label, sizeof(label), menu_ui::text("Controller %d"), i + 1);
        ImGui::SetNextItemWidth(200);
        const auto row_id=std::string(label)+"###controller_player_"+std::to_string(i);
        ch |= menu_ui::Combo(row_id.c_str(), &s.pad_player[i], kPadChoices, 5);
        ImGui::SameLine();
        if (info.pads[i].empty()) menu_ui::TextColored(kDim, "(not connected)");
        else menu_ui::TextColored(kDim, "%s", info.pads[i].c_str());
    }
    help("Controllers are numbered in the order they were connected. By default the keyboard, the mouse and\n"
         "controller 1 all play player 1, and every further controller the next player.\n"
         "Over the internet with Parsec or Steam Remote Play Together, the remote players' controllers show\n"
         "up here like your own.");
    if (menu_ui::Button("Reset players to defaults")) { s.reset_players(); ch = true; }
    menu_ui::SeparatorText("Split screen");
    static const char* kSplit[] = {"Automatic (side by side in widescreen)", "Top and bottom", "Side by side"};
    ImGui::SetNextItemWidth(360);
    ch |= menu_ui::Combo("Two players", &s.split_two, kSplit, 3);
    help("How the screen is shared by two players; applies from the next match.\n"
         "Three and four players always share it in quarters.");
    ImGui::PopTextWrapPos();
    return ch;
}

bool draw_player_cheats(Settings& s, const MenuInfo& info, const ssne::ModState& state) {
    bool ch = false;
    const bool client = info.network && !info.network_host;
    const bool cheats_enabled = info.cheats_available && !client;
    ImGui::BeginDisabled(!cheats_enabled);
    ch |= menu_ui::Checkbox("Invulnerable", &s.cheat_invulnerable);
    trace_crosshair_widget("cheat_god",cheats_enabled);
    help("Nothing hurts Sam: health and armor stay where they are (enemies, falls, lava, drowning).");
    ch |= menu_ui::Checkbox("Infinite ammo", &s.cheat_infinite_ammo);
    trace_crosshair_widget("cheat_ammo",cheats_enabled);
    help("Every weapon fires without using ammo (fills the ammo once when turned on).");
    ch |= menu_ui::Checkbox("All weapons", &s.cheat_all_weapons);
    trace_crosshair_widget("cheat_weapons",cheats_enabled);
    help("Every weapon, with full ammo for all of them (filled when turned on and at each level start).");
    ImGui::EndDisabled();
    draw_rapid_fire(info.mod_controls, state);

    ImGui::BeginDisabled(!cheats_enabled);
    int speed = client ? info.host_speed_percent : s.cheat_speed;
    int jump = client ? info.host_jump_percent : s.cheat_jump;
    if (speed > 0) {
        ImGui::SetNextItemWidth(260);
        if (menu_ui::SliderInt("Movement speed", &speed, 100, 300, "%d%%")) { s.cheat_speed = speed; ch = true; }
        trace_crosshair_widget("cheat_speed", cheats_enabled);
        help("How fast Sam runs, in the air and on skates too. 100% is the game's own speed.");
    }
    if (jump > 0) {
        ImGui::SetNextItemWidth(260);
        if (menu_ui::SliderInt("Jump height", &jump, 100, 500, "%d%%")) { s.cheat_jump = jump; ch = true; }
        trace_crosshair_widget("cheat_jump", cheats_enabled);
        help("How high Sam jumps. 100% is the game's own height.");
    }
    if (info.network) menu_ui::SeparatorText("Host player");
    if (client) {
        menu_ui::TextDisabled("Flying");
        trace_crosshair_widget("cheat_fly", false);
        menu_ui::TextDisabled("Damage");
        menu_ui::TextDisabled("Unlock everything");
        trace_crosshair_widget("cheat_unlock", false);
    } else {
        ch |= menu_ui::Checkbox("Flying", &s.cheat_fly);
        trace_crosshair_widget("cheat_fly",cheats_enabled);
        help("The game's own debug flight: no gravity, and Sam passes through walls and floors (it's easy to\n"
             "leave the level: turn it off above solid ground). Move and look as usual; hold jump to fly up and\n"
             "fire to fly down.");
        ImGui::SetNextItemWidth(300);
        ch |= menu_ui::SliderInt("Damage", &s.cheat_damage, 100, 1000, "%d%%");
        help("How much damage Sam's weapons do. 100% is the game's own damage.");
        ch |= menu_ui::Checkbox("Unlock everything", &s.cheat_unlock_all);
        trace_crosshair_widget("cheat_unlock",cheats_enabled);
        help("All original, lost and Extended levels, the gallery and treasure cheats.\n"
             "Switch off to use your saved progress again.");
    }
    ImGui::EndDisabled();
    const bool can_reset = !client && (info.cheats_available || state.active);
    ImGui::BeginDisabled(!can_reset);
    if (menu_ui::Button("Turn all cheats off")) {
        s.reset_cheats();
        if (info.network) {
            if (info.mod_controls.apply) info.mod_controls.apply({});
            if (info.mod_controls.apply_local) info.mod_controls.apply_local({});
        } else ssne::mod_options({});
        ch = true;
    }
    trace_crosshair_widget("cheat_off", can_reset);
    ImGui::EndDisabled();
    return ch;
}

bool tab_cheats(Settings& s, const MenuInfo& info) {
    bool changed = false;
    auto state = ssne::mod_state();
    // In single player the mod heartbeat stops while the F12 menu pauses the guest.
    if (!info.network && ssne::paused()) state.active = state.available && g_mod_level_at_pause;
    const char* labels[] = {"Player & weapons", "Enemies & items", "Aim assist & displays"};
    const char* ids[] = {"cheat_section_player", "cheat_section_enemies", "cheat_section_aim"};
    if (!ImGui::BeginTabBar("##cheat-sections")) return false;
    for (int i = 0; i < 3; ++i) {
        const bool active = menu_ui::BeginTabItem(labels[i], nullptr, g_cheat_section == i ? ImGuiTabItemFlags_SetSelected : 0);
        trace_crosshair_widget(ids[i]);
        if (!active) continue;
        ImGui::BeginChild("##cheat-body");
        ImGui::PushTextWrapPos(0);
        if (info.network) {
            if (i == 2) menu_ui::TextColored(kAccent, "Only on this PC");
            else menu_ui::TextColored(kDim, info.network_host ? "You control these session settings." : "Only the host can change these settings.");
        }
        if (i == 0 && !info.cheats_available)
            menu_ui::TextWrapped("Cheat hooks are unavailable for this disc revision.");
        if (!state.active && i != 0) menu_ui::TextDisabled("Load a level to use these controls.");
        if (i == 0) changed |= draw_player_cheats(s, info, state);
        else if (i == 1) draw_spawn_controls(info.mod_controls, state);
        else draw_aim_controls(info.mod_controls, state);
        ImGui::PopTextWrapPos();
        ImGui::EndChild();
        ImGui::EndTabItem();
    }
    ImGui::EndTabBar();
    g_cheat_section = -1;
    return changed;
}

bool tab_gamepad(Settings& s, const MenuInfo& info) {
    ImGui::PushTextWrapPos(0.f);
    bool ch = false;
    if (info.pad_name.empty()) menu_ui::TextColored(kWarn, "No controller connected (plug one in at any time).");
    else menu_ui::TextColored(kDim, "Controller: %s", info.pad_name.c_str());
    menu_ui::TextColored(kDim, "Left stick = move, right stick = look. Back/Select opens this menu.");
    menu_ui::SeparatorText("Sticks and triggers");
    ImGui::SetNextItemWidth(300);
    ch |= slider_pct("Stick deadzone", s.pad_deadzone, 0.0f, 0.5f);
    help("Stick movement smaller than this is ignored (fixes drift). The rest of the range is rescaled.");
    ImGui::SetNextItemWidth(300);
    ch |= slider_pct("Look sensitivity", s.look_sens, 0.25f, 3.0f);
    ImGui::SetNextItemWidth(300);
    ch |= slider_pct("Trigger click point", s.trigger_threshold, 0.1f, 1.0f);
    help("How far an analog trigger must be pulled to also press the GameCube's digital L/R click.");
    ch |= menu_ui::Checkbox("Invert look Y", &s.pad_invert_y);
    ch |= menu_ui::Checkbox("Swap sticks (left = look, right = move)", &s.swap_sticks);
    menu_ui::SeparatorText("Rumble");
    ch |= menu_ui::Checkbox("Rumble", &s.rumble);
    help("The GameCube controller's vibration (taking damage, explosions, heavy weapons), on your gamepad.\n"
         "Works with Xbox, PlayStation, Switch Pro and most other controllers.");
    ImGui::BeginDisabled(!s.rumble);
    ImGui::SetNextItemWidth(300);
    ch |= slider_pct("Rumble strength", s.rumble_strength, 0.1f, 1.0f);
    ImGui::SameLine();
    if (menu_ui::Button("Test")) g_rumble_test = true;
    ImGui::EndDisabled();
    menu_ui::SeparatorText("Buttons");
    if (menu_ui::Button("Xbox layout (A jumps)")) { s.pad_preset_xbox(); ch = true; }
    help("A jump (also selects in menus and skips cutscenes), X use, B back, Y the GameCube's Z,\n"
         "LB / RB switch weapons, RT fire, Start pause. The default.");
    ImGui::SameLine();
    if (menu_ui::Button("GameCube layout")) { s.pad_preset_gamecube(); ch = true; }
    help("The buttons in the GameCube controller's positions: A use / select, B, X and Y as on the GameCube,\n"
         "LT jump (analog, like the GameCube's L), RT fire, RB the Z button.");
    ImGui::SameLine();
    if (menu_ui::Button("Swap A/B and X/Y")) {
        std::swap(s.pad[ACT_A], s.pad[ACT_B]);
        std::swap(s.pad[ACT_X], s.pad[ACT_Y]);
        ch = true;
    }
    help("For a Switch Pro / Nintendo-layout controller with the GameCube layout.");
    {
        static const char* kIds[] = {"auto", "keyboard", "gamecube", "xbox", "playstation"};
        static const char* kNames[] = {"Automatic (what I use)", "Keyboard & mouse", "GameCube", "Xbox", "PlayStation"};
        int cur = 0;
        for (int i = 0; i < 5; i++) if (s.prompts == kIds[i]) cur = i;
        ImGui::SetNextItemWidth(300);
        if (menu_ui::Combo("On-screen buttons", &cur, kNames, 5)) { s.prompts = kIds[cur]; ch = true; }
        help("The buttons the game shows in menus and hints (\"A Select\", \"Press A to skip\").\n"
             "Automatic shows your keys and mouse buttons, or Xbox / PlayStation buttons when you play with a\n"
             "controller, matching your bindings.");
    }
    menu_ui::TextColored(kDim, "Click a slot, then press a controller button or pull a trigger. Right-click clears. Esc cancels.");
    if (ImGui::BeginTable("##pad", 2, ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_SizingStretchProp)) {
        menu_ui::TableSetupColumn("GameCube control", ImGuiTableColumnFlags_WidthStretch, 1.2f);
        menu_ui::TableSetupColumn("Controller", ImGuiTableColumnFlags_WidthStretch, 1.4f);
        ImGui::TableHeadersRow();
        for (int a = kFirstButtonAction; a < ACT_HAND_GRENADE; a++) {
            ImGui::TableNextRow();
            ImGui::TableSetColumnIndex(0);
            ImGui::AlignTextToFramePadding();
            menu_ui::TextUnformatted(action_name(a));
            ImGui::TableSetColumnIndex(1);
            if (bind_button(s.pad[a], true, a, 0)) { s.pad[a] = Bind{}; ch = true; }
        }
        ImGui::EndTable();
    }
    ImGui::Spacing();
    if (menu_ui::Button("Reset gamepad to defaults")) { s.reset_gamepad(); ch = true; }
    ImGui::PopTextWrapPos();
    return ch;
}

bool tab_states(Settings& s, const MenuInfo& info) {
    bool ch = false;
    menu_ui::TextWrapped("Save the game exactly where you are and come back to that moment later. F5 saves to the "
                       "selected slot and F9 loads it (Shift+F5 picks the next slot).");
    ImGui::PushStyleColor(ImGuiCol_Text, kDim);
    if(!info.network) menu_ui::TextWrapped("Loading a state also puts the memory card back as it was when the state was saved "
                       "(the card as it was before loading is kept as a .bak file next to it).");
    ImGui::PopStyleColor();
    if(info.network) menu_ui::TextWrapped(info.network_host?"The host saves and restores the shared cooperative session in these slots.":"The host controls shared saves. Your local profile is kept separate.");
    if (!info.states_available) menu_ui::TextColored(kWarn, info.network && !info.network_host ? "Only the host can save or load this session." : "Save states are available once the game is running.");
    ImGui::Spacing();
    ImGui::BeginDisabled(!info.states_available);
    for (int i = 0; i < 5; i++) {
        const MenuInfo::Slot& sl = info.slots[i];
        ImGui::PushID(i);
        bool selected = s.state_slot == i + 1;
        if (menu_ui::RadioButton("##sel", selected)) { s.state_slot = i + 1; ch = true; }
        if (ImGui::IsItemHovered()) menu_ui::SetTooltip("Use this slot for F5 / F9");
        ImGui::SameLine();
        ImVec2 thumb(128, 90);
        if (sl.tex) ImGui::Image((ImTextureID)(intptr_t)sl.tex, thumb);
        else ImGui::Dummy(thumb);
        ImGui::SameLine();
        ImGui::BeginGroup();
        menu_ui::Text("Slot %d", i + 1);
        if (sl.exists) menu_ui::TextColored(kDim, "%s", sl.when.c_str());
        else menu_ui::TextColored(kDim, "empty");
        if (menu_ui::Button("Save")) { g_state_req_slot = i + 1; g_state_req_save = true; }
        ImGui::SameLine();
        ImGui::BeginDisabled(!sl.exists);
        if (menu_ui::Button("Load")) { g_state_req_slot = i + 1; g_state_req_save = false; }
        ImGui::EndDisabled();
        ImGui::EndGroup();
        ImGui::PopID();
    }
    ImGui::EndDisabled();
    if (!info.states_dir.empty()) menu_ui::TextColored(kDim, "Folder: %s", info.states_dir.c_str());
    return ch;
}

} // namespace

bool menu_take_crosshair_reload() {const bool requested=g_crosshair_reload;g_crosshair_reload=false;return requested;}
bool menu_take_rumble_test() {
    bool t = g_rumble_test;
    g_rumble_test = false;
    return t;
}

bool menu_open() { return g_open; }
void menu_snapshot_mod_level() { g_mod_level_at_pause = ssne::mod_state().active; }
bool menu_cheats_selected() { return g_open && (g_select_tab == 7 || (g_select_tab < 0 && g_cheats_selected)); }
void menu_select_cheats_section(int section) { g_cheat_section = std::clamp(section, 0, 2); }
void menu_trace_cheat_widget(const char* id, bool enabled) { trace_crosshair_widget(id, enabled); }
bool menu_take_state_request(int& slot, bool& save) {
    if (!g_state_req_slot) return false;
    slot = g_state_req_slot;
    save = g_state_req_save;
    g_state_req_slot = 0;
    return true;
}
bool menu_take_exit_request() { bool r = g_exit_requested; g_exit_requested = false; return r; }
void menu_set_open(bool open) { g_open = open; if (!open) {g_cap.active = false;g_capture_warning=nullptr;g_cheats_selected=false;g_cheat_section=-1;} }
void menu_select_tab(int tab) { g_select_tab = tab; }
bool menu_capturing() { return g_open && g_cap.active; }

bool menu_handle_event(const SDL_Event& e, Settings& s, bool& changed) {
    if (!menu_capturing()) return false;
    if(e.type==SDL_WINDOWEVENT && (e.window.event==SDL_WINDOWEVENT_FOCUS_LOST || e.window.event==SDL_WINDOWEVENT_MINIMIZED)){g_cap.active=false;g_capture_warning=nullptr;return false;}
    if (e.type == SDL_KEYDOWN && e.key.keysym.scancode == SDL_SCANCODE_ESCAPE) { g_cap.active = false;g_capture_warning=nullptr; return true; }
    if(g_cap.multiplayer && (e.type==SDL_CONTROLLERBUTTONDOWN || (e.type==SDL_CONTROLLERAXISMOTION && std::abs(e.caxis.value)>24000))){
        g_capture_warning="Choose a keyboard key or mouse button. The wheel and gamepad are not supported here.";return true;
    }
    if (!g_cap.pad) {
        if (e.type == SDL_KEYDOWN && !e.key.repeat) {
            SDL_Scancode sc = e.key.keysym.scancode;
            if (sc == SDL_SCANCODE_F12 && !g_cap.multiplayer) return true;  // reserved for the menu
            changed |= assign(s, Bind::key(sc));
            return true;
        }
        if (e.type == SDL_MOUSEBUTTONDOWN) {
            if (ImGui::GetIO().WantCaptureMouse && e.button.button == SDL_BUTTON_LEFT && !ImGui::IsAnyItemHovered())
                return false;  // clicking empty menu space: not a binding
            changed |= assign(s, Bind::mouse(e.button.button));
            return true;
        }
        if (e.type == SDL_MOUSEWHEEL && e.wheel.y != 0) {
            int dy = e.wheel.direction == SDL_MOUSEWHEEL_FLIPPED ? -e.wheel.y : e.wheel.y;
            changed |= assign(s, Bind::wheel(dy));
            return true;
        }
        if (e.type == SDL_KEYUP || e.type == SDL_KEYDOWN || e.type == SDL_TEXTINPUT) return true;
    } else {
        if (e.type == SDL_CONTROLLERBUTTONDOWN) {
            if (e.cbutton.button == SDL_CONTROLLER_BUTTON_BACK) { g_cap.active = false; return true; }  // reserved
            changed |= assign(s, Bind::button(SDL_GameControllerButton(e.cbutton.button)));
            return true;
        }
        if (e.type == SDL_CONTROLLERAXISMOTION && e.caxis.value > 24000 &&
            (e.caxis.axis == SDL_CONTROLLER_AXIS_TRIGGERLEFT || e.caxis.axis == SDL_CONTROLLER_AXIS_TRIGGERRIGHT)) {
            changed |= assign(s, Bind::axis(SDL_GameControllerAxis(e.caxis.axis)));
            return true;
        }
    }
    return false;
}

bool draw_menu(Settings& s, const MenuInfo& info) {
    trace_crosshair_reset();
    menu_ui::set_language(s.game_language>=0?unsigned(s.game_language):unsigned(info.crosshair_language));
    if (!g_open) {write_crosshair_ui_trace(s, info);return false;}
    bool ch = false;
    const ImGuiViewport* vp = ImGui::GetMainViewport();
    ImVec2 size(std::min(760.f, vp->Size.x - 40), std::min(640.f, vp->Size.y - 40));
    ImGui::SetNextWindowPos(ImVec2(vp->Pos.x + vp->Size.x * 0.5f, vp->Pos.y + vp->Size.y * 0.5f), ImGuiCond_Once, ImVec2(0.5f, 0.5f));
    ImGui::SetNextWindowSize(size, ImGuiCond_Always);
    ImGui::SetNextWindowBgAlpha(1.0f);
    bool open = true;
    menu_ui::Begin("Settings", &open, ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoResize |
                                        ImGuiWindowFlags_NoSavedSettings);
    if(trace_crosshair_ui()){g_crosshair_ui_window_a=ImGui::GetWindowPos();const auto bounds=ImGui::GetWindowSize();g_crosshair_ui_window_b={g_crosshair_ui_window_a.x+bounds.x,g_crosshair_ui_window_a.y+bounds.y};const auto list=ImGui::GetWindowDrawList();g_crosshair_ui_clip_a=list->GetClipRectMin();g_crosshair_ui_clip_b=list->GetClipRectMax();}
    menu_ui::TextColored(kAccent, "SERIOUS SAM: NEXT ENCOUNTER NATIVE - Settings");
    menu_ui::TextWrapped("F12 / Esc closes settings. Insert opens Cheats.");
    const char* language_names[]={"Game setting (automatic)","English","Deutsch","Français"};
    int language=s.game_language+1;ImGui::SetNextItemWidth(230);
    if(menu_ui::BeginCombo("Game and menu language###menu_language",language_names[std::clamp(language,0,3)])){
        for(int i=0;i<4;++i){
            const bool picked=menu_ui::Selectable(language_names[i],language==i);
            trace_crosshair_widget("language_"+std::to_string(i));
            if(picked){s.game_language=i-1;ch=true;menu_ui::set_language(s.game_language>=0?unsigned(s.game_language):unsigned(info.crosshair_language));}
        }
        ImGui::EndCombo();
    }
    trace_crosshair_widget("language");
    help("F12 changes immediately. The game language changes after restarting the game.");
    if(s.game_language>=0 && s.game_language!=info.crosshair_language) {
        ImGui::PushTextWrapPos(0.f);
        menu_ui::TextColored(kWarn,"Restart the game to apply this language to the original menus.");
        ImGui::PopTextWrapPos();
    }
    ImGui::BeginDisabled(info.network);
    ch |= menu_ui::Checkbox("Pause in this menu", &s.pause_in_menu);
    ImGui::SameLine();
    ch |= menu_ui::Checkbox("Pause in the background", &s.pause_unfocused);
    if (ImGui::IsItemHovered()) menu_ui::SetTooltip("Pause and silence the game while its window isn't focused (Alt+Tab).");
    ImGui::EndDisabled();
    if(info.network && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) menu_ui::SetTooltip("The shared cooperative game continues while this PC has its settings open or is in the background.");
    ImGui::SameLine();
    ch |= menu_ui::Checkbox("Skip intros", &s.skip_intros);
    if (ImGui::IsItemHovered())
        menu_ui::SetTooltip("Start at the main menu: the logos, intro videos and title screen are skipped\n"
                          "(the memory card check stays). Applies from the next start.");
    ImGui::SameLine();
    if (menu_ui::Button("Exit game")) g_exit_requested = true;
    if(g_capture_warning){ImGui::PushStyleColor(ImGuiCol_Text,kWarn);menu_ui::TextWrapped("%s",menu_ui::text(g_capture_warning));ImGui::PopStyleColor();}
    if (ImGui::BeginTabBar("##tabs")) {
        if (menu_ui::BeginTabItem("Graphics", nullptr, g_select_tab == 0 ? ImGuiTabItemFlags_SetSelected : 0)) { ImGui::BeginChild("##g"); ch |= tab_graphics(s, info); ImGui::EndChild(); ImGui::EndTabItem(); }
        const bool hd_tab = menu_ui::BeginTabItem("HD");
        trace_crosshair_widget("tab_hd");
        if (hd_tab) { ch |= tab_hd(s, info); ImGui::EndTabItem(); }
        if (menu_ui::BeginTabItem("Audio", nullptr, g_select_tab == 1 ? ImGuiTabItemFlags_SetSelected : 0)) { ImGui::BeginChild("##a"); ch |= tab_audio(s); ImGui::EndChild(); ImGui::EndTabItem(); }
        const bool keyboard_tab = menu_ui::BeginTabItem("Keyboard & Mouse", nullptr, g_select_tab == 2 ? ImGuiTabItemFlags_SetSelected : 0);
        trace_crosshair_widget("tab_keyboard");
        if (keyboard_tab) { ImGui::BeginChild("##k"); ch |= tab_keyboard(s); ImGui::EndChild(); ImGui::EndTabItem(); }
        if (menu_ui::BeginTabItem("Gamepad", nullptr, g_select_tab == 3 ? ImGuiTabItemFlags_SetSelected : 0)) { ImGui::BeginChild("##p"); ch |= tab_gamepad(s, info); ImGui::EndChild(); ImGui::EndTabItem(); }
        const bool players_tab=menu_ui::BeginTabItem("Players",nullptr,g_select_tab==6?ImGuiTabItemFlags_SetSelected:0);trace_crosshair_widget("tab_players");
        if(players_tab){ImGui::BeginChild("##pl");ch|=tab_players(s,info);ImGui::EndChild();ImGui::EndTabItem();}
        const bool cheats_tab=menu_ui::BeginTabItem("Cheats", nullptr, g_select_tab == 7 ? ImGuiTabItemFlags_SetSelected : 0);
        trace_crosshair_widget("tab_cheats");
        if (cheats_tab) {
            if (!g_cheats_selected && g_cheat_section < 0) g_cheat_section = 0;
            ch |= tab_cheats(s, info);
            ImGui::EndTabItem();
        }
        g_cheats_selected = cheats_tab;
        if (menu_ui::BeginTabItem("Save states", nullptr, g_select_tab == 5 ? ImGuiTabItemFlags_SetSelected : 0)) { ImGui::BeginChild("##s"); ch |= tab_states(s, info); ImGui::EndChild(); ImGui::EndTabItem(); }
        const bool hotkeys_tab=menu_ui::BeginTabItem("Hotkeys",nullptr,g_select_tab==4?ImGuiTabItemFlags_SetSelected:0);trace_crosshair_widget("tab_hotkeys");
        if(hotkeys_tab){ImGui::BeginChild("##h");ch|=tab_hotkeys(s);ImGui::EndChild();ImGui::EndTabItem();}
        ImGui::EndTabBar();
        g_select_tab = -1;
    }
    ImGui::End();
    if (!open) menu_set_open(false);
    write_crosshair_ui_trace(s, info);
    return ch;
}

} // namespace port
