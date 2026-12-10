// Original PAL HUD layout, confirmed by its wheel constructor and update.
constexpr uint32_t kWheelItems = 0x22C;
constexpr uint32_t kWheelItemStride = 0x24;
constexpr uint32_t kWheelBackdrop = 0x3DC;
constexpr uint32_t kWheelShown = 0x3E0;
constexpr uint32_t kWheelChoice = 0x3E4;
constexpr uint32_t kWheelLastDirection = 0x3E8;
constexpr uint32_t kWheelChoiceValid = 0x3EC;
constexpr unsigned kWheelColumns = (kWheelBackdrop-kWheelItems)/kWheelItemStride;
constexpr int kWheelNoOwner = -2;
constexpr uint32_t kWheelOpenCloseFunction = 0x800BDF80;
constexpr uint32_t kWheelUpdateFunction = 0x800BE184;
constexpr uint32_t kWheelHasSelectionFunction = 0x800BE174;
constexpr uint32_t kWheelOpeningCaller = 0x800C4C14;
constexpr uint32_t kWheelReleaseCaller = 0x800C4DD8;
constexpr uint32_t kWheelClosingCaller = 0x800C4E78;

PPCFunc g_original_wheel_open_close = nullptr;
PPCFunc g_original_wheel_update = nullptr;
PPCFunc g_original_wheel_has_selection = nullptr;
std::atomic<int> g_mouse_wheel_selection{kWheelNoOwner};
std::mutex g_wheel_view_mutex;
NativeWeaponWheelView g_wheel_view;
struct WheelRemoteSelection {
    uint32_t hud = 0;
    uint32_t actor = 0;
    int weapon = -1;
    int64_t deadline = 0;
};
std::array<WheelRemoteSelection,8> g_wheel_remote_selection{};

bool wheel_memory(uint32_t address,unsigned size) {
    return address >= 0x80000000u && address <= guest_ram_end()-size;
}

uint32_t wheel_local_player() {
    if (mem_read32(game_address(0x802DB0E0u)) != 4) return 0;
    if (g_netplay_active) {
        const int slot = netplay_local_player();
        return slot >= 0 && unsigned(slot) < native_party_capacity()
            ? mem_read32(native_party_registry()+unsigned(slot)*4) : 0;
    }
    return g_port_player[std::clamp(g_kbm_port.load(),0,3)];
}

uint32_t wheel_player_hud(uint32_t player) {
    if (!wheel_memory(player,0x6C8u) || mem_read32(player+0x48u) != game_address(0x80212268u)) return 0;
    const uint32_t hud = mem_read32(player+0x374u);
    return wheel_memory(hud,kWheelChoiceValid+4) ? hud : 0;
}

bool wheel_slot_selectable(uint32_t hud,int id) {
    if (id < 0 || unsigned(id) >= kWheelColumns) return false;
    const uint32_t slot = hud+kWheelItems+unsigned(id)*kWheelItemStride;
    return mem_read32(slot+0x14u) && mem_read32(slot+0x18u) &&
        wheel_memory(mem_read32(slot),0x38u);
}

void wheel_apply_mouse_choice(uint32_t hud,int id) {
    const bool retain = wheel_slot_selectable(hud,id);
    if (retain) mem_write32(hud+kWheelChoice,uint32_t(id));
    mem_write32(hud+kWheelChoiceValid,retain?1u:0u);
    // Drop the analog direction cache when switching to the mouse. The
    // original stick can select the same direction again when control returns.
    mem_write32(hud+kWheelLastDirection,0xFFFFFFFFu);
}

void publish_native_wheel_view(uint32_t hud,uint32_t local) {
    if (hud != wheel_player_hud(local)) return;
    const bool open = mem_read32(hud+kWheelShown) != 0;
    const int equipped = int(mem_read32(local+0x5DCu));
    std::lock_guard lock(g_wheel_view_mutex);
    if (!open && !g_wheel_view.open && g_wheel_view.equipped == equipped) return;
    g_wheel_view.open = open;
    g_wheel_view.equipped = equipped;
    g_wheel_view.entries.clear();
    if (!open) return;
    for (unsigned index=0; index<kWheelColumns; ++index) {
        const auto slot = hud+kWheelItems+index*kWheelItemStride;
        if (!mem_read32(slot+0x14u) || !wheel_memory(mem_read32(slot),0x38u)) continue;
        const float x = u2f(mem_read32(slot+0x8u));
        const float y = u2f(mem_read32(slot+0xCu));
        if (!std::isfinite(x) || !std::isfinite(y) || std::abs(x)>320.f || std::abs(y)>224.f) continue;
        g_wheel_view.entries.push_back({int(index),x,y,32.f,wheel_slot_selectable(hud,int(index))});
    }
}

void refresh_native_wheel_equipped(uint32_t actor) {
    if (!g_original_wheel_update || actor != wheel_local_player()) return;
    if (const auto hud = wheel_player_hud(actor)) {
        if (!mem_read32(hud+kWheelShown)) publish_native_wheel_view(hud,actor);
    }
}

bool wheel_actor_is_local(uint32_t actor) {
    return g_netplay_active ? actor == wheel_local_player()
                            : player_port(actor) == g_kbm_port.load();
}

void hle_wheel_open_close(PPCContext& context) {
    const uint32_t hud = context.r[3];
    const bool open = context.r[4] != 0;
    const auto caller = context.lr;
    const auto actor = context.r[31];
    ssne_call_original(context,kWheelOpenCloseFunction,g_original_wheel_open_close);
    uint32_t local = wheel_local_player();
    // In the stock player-input routine r31 carries the actor that owns this HUD.
    if ((caller == kWheelOpeningCaller || caller == kWheelClosingCaller) &&
        hud == wheel_player_hud(actor) && wheel_actor_is_local(actor))
        local = actor;
    if (wheel_memory(hud,kWheelChoiceValid+4)) publish_native_wheel_view(hud,local);
    if (!open)
        for (auto& pending : g_wheel_remote_selection)
            if (pending.hud == hud) pending = {};
}

void hle_wheel_update(PPCContext& context) {
    const uint32_t hud = context.r[3];
    const uint32_t local = wheel_local_player();
    if (hud && hud == wheel_player_hud(local)) {
        const int selection = g_mouse_wheel_selection.load(std::memory_order_relaxed);
        if (selection != kWheelNoOwner && mem_read32(hud+kWheelShown)) wheel_apply_mouse_choice(hud,selection);
        publish_native_wheel_view(hud,local);
    }
    ssne_call_original(context,kWheelUpdateFunction,g_original_wheel_update);
}

void hle_wheel_has_selection(PPCContext& context) {
    const uint32_t hud = context.r[3];
    if (context.lr == kWheelReleaseCaller && wheel_memory(hud,kWheelChoiceValid+4) &&
        mem_read32(hud+kWheelShown)) {
        const auto actor = context.r[31];
        int selection = hud == wheel_player_hud(actor) && wheel_actor_is_local(actor)
            ? g_mouse_wheel_selection.load(std::memory_order_relaxed) : kWheelNoOwner;
        if (selection == kWheelNoOwner && g_netplay_active && !replica_simulation())
            for (auto& pending : g_wheel_remote_selection) {
                if (pending.hud != hud) continue;
                if (now_ms() <= pending.deadline && wheel_player_hud(pending.actor) == hud)
                    selection = pending.weapon;
                pending = {};
                break;
            }
        if (selection != kWheelNoOwner) wheel_apply_mouse_choice(hud,selection);
    }
    ssne_call_original(context,kWheelHasSelectionFunction,g_original_wheel_has_selection);
}

void install_native_weapon_wheel_input() {
    if (mem_read32(0x80000000u) != 0x47334250u ||
        mem_read32(kWheelOpenCloseFunction) != 0x9421FFD8u ||
        mem_read32(kWheelUpdateFunction) != 0x9421FFB0u ||
        mem_read32(kWheelHasSelectionFunction) != 0x806303ECu ||
        mem_read32(kWheelHasSelectionFunction+4) != 0x4E800020u) return;
    const auto* open = ssne_find_func(kWheelOpenCloseFunction);
    const auto* update = ssne_find_func(kWheelUpdateFunction);
    const auto* selected = ssne_find_func(kWheelHasSelectionFunction);
    if (!open || !update || !selected) return;
    g_original_wheel_open_close = open->func;
    g_original_wheel_update = update->func;
    g_original_wheel_has_selection = selected->func;
    {
        std::lock_guard lock(g_wheel_view_mutex);
        g_wheel_view = {};
        g_wheel_view.available = true;
    }
    ssne_install_hook(kWheelOpenCloseFunction,hle_wheel_open_close);
    ssne_install_hook(kWheelUpdateFunction,hle_wheel_update);
    ssne_install_hook(kWheelHasSelectionFunction,hle_wheel_has_selection);
}
