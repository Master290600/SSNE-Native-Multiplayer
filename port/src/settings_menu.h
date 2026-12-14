// In-game settings menu (F12, or Back/Select on a gamepad). Dear ImGui window with Graphics, Audio,
// Keyboard & Mouse and Gamepad tabs, including input rebinding.
#pragma once
#include <SDL.h>

#include <string>
#include <vector>

#include "settings.h"
#include "mod_menu.h"

namespace port {

struct MenuInfo {
    bool network = false, network_host = false;
    void (*bot_controls)() = nullptr;
    bool gpu_active = false;        // GPU renderer running (resolution slider available)
    bool hd_pack_available = false;
    bool hd_model_choices_available = false;
    bool hd_weapon_models_active = false;
    bool hd_hands_active = false;
    std::string renderer_info;      // e.g. "NVIDIA GeForce RTX 4060 ..."
    int out_w = 0, out_h = 0;       // current GPU output size
    int current_scale = 0;          // internal resolution in use (with automatic resolution: what it picked)
    int native_h = 0;               // native resolution in use: image height in pixels (0 = a whole-number scale)
    float gpu_ms = 0;               // measured GPU time per frame (0 = unknown)
    bool display_synced = false;    // the game is currently ticking with the display (sync_display active)
    int aniso_active = 1;           // anisotropic filtering level in use (capped by the GPU)
    int msaa_active = 1;            // MSAA samples in use (the driver may allow fewer than chosen)
    std::string pad_name;           // connected controller, empty if none
    std::string pads[4];            // controllers by slot (in the order connected), empty where none
    std::vector<std::string> displays;  // monitor names (index = SDL display index)
    std::string settings_path;
    // Display-thread cached custom-crosshair state; no file scans/decoding in UI frames.
    std::string crosshair_directory, crosshair_error;
    std::vector<std::string> crosshair_files;
    uintptr_t crosshair_preview_tex = 0;
    int crosshair_preview_w = 0, crosshair_preview_h = 0;
    float crosshair_preview_u0 = 0, crosshair_preview_v0 = 0, crosshair_preview_u1 = 1, crosshair_preview_v1 = 1;
    int crosshair_language = 0;  // 0 English, 1 German, 2 French (the selected game language)

    // Save states
    struct Slot { bool exists = false; std::string when; uint64_t tex = 0; int w = 0, h = 0; };
    Slot slots[5];
    bool states_available = false;  // the game is running (states can be saved / loaded)
    bool cheats_available = false;  // the game's cheat code was found (verified USA/PAL revision)
    std::string states_dir;
    bool native_vulkan_active = false;
    bool zink_active = false;       // the active OpenGL driver is Mesa Zink
    ModMenuControls mod_controls;
    int host_speed_percent = 0, host_jump_percent = 0;
};

bool menu_open();
bool menu_cheats_selected();
void menu_snapshot_mod_level();   // called as the offline simulation enters a pause
void menu_select_cheats_section(int section);
void menu_trace_cheat_widget(const char* id, bool enabled);
void menu_set_open(bool open);
void menu_select_tab(int tab);    // 0 graphics, 1 audio, 2 keyboard & mouse, 3 gamepad, 4 hotkeys, 5 save states, 6 players, 7 cheats
bool menu_capturing();              // waiting for a key/button to bind
bool menu_take_exit_request();     // the "Exit game" button was pressed (cleared by this call)
bool menu_take_crosshair_reload();  // refresh folder and reload the selected PNG (cleared by this call)
bool menu_take_rumble_test();       // the "Test rumble" button was pressed (cleared by this call)
bool menu_take_state_request(int& slot, bool& save);  // a Save / Load button was pressed (slot 1..5)

// Feed SDL events first; returns true if the event was consumed by a pending rebind.
// Sets `changed` when a binding was assigned.
bool menu_handle_event(const SDL_Event& e, Settings& s, bool& changed);

// Draws the menu when open. Returns true if any setting changed this frame.
bool draw_menu(Settings& s, const MenuInfo& info);

} // namespace port
