// An authored type 54 uses the ordinary model and relocation metadata.
// Its reserved score field marks hand-grenade ammunition instead of treasure.
// The original pickup object still controls collision, lifetime, and ownership.
constexpr uint32_t kHandGrenadePickupType = 54;
constexpr uint32_t kHandGrenadePickupTag = 0x4847524Eu; // HGRN
constexpr uint32_t kHandGrenadePickupVtable = 0x80214448u;
constexpr uint32_t kPlayerAcceptPickup = 0x800C10F4u;
constexpr uint32_t kCustomPickupSingleOwner = 0x800C8CBCu;
constexpr uint32_t kPickupUpdate = 0x800C7658u;
constexpr uint32_t kPickupSetVisible = 0x800C8594u;
constexpr int kHandGrenadePickupAmount = 2;
constexpr int kHandGrenadePickupLimit = 10;

PPCFunc g_player_accept_pickup = nullptr;
PPCFunc g_custom_pickup_single_owner = nullptr;
PPCFunc g_pickup_update = nullptr;
std::set<uint32_t> g_hidden_hand_grenade_pickups;
std::set<uint32_t> g_authored_hand_grenade_pickups;
std::set<uint32_t> g_hand_grenade_pickup_draw_traces;
std::map<uint32_t, uint32_t> g_hand_grenade_pickup_full_traces;

bool is_authored_hand_grenade_pickup(uint32_t pickup) {
    if (!hand_grenade_readable(pickup, 0x184u) ||
        mem_read32(pickup + 0x48u) != kHandGrenadePickupVtable ||
        mem_read32(pickup + 0x180u) != kHandGrenadePickupType)
        return false;
    const auto config = mem_read32(pickup + 0xDCu);
    if (!hand_grenade_readable(config, 0x30u) || mem_read32(config) != kHandGrenadePickupType)
        return false;
    const auto metadata = mem_read32(config + 0x2Cu);
    return hand_grenade_readable(metadata, 8) &&
        mem_read32(metadata + 4) == kHandGrenadePickupTag;
}

bool trace_hand_grenade_pickup() {
    static const bool enabled = getenv("SSNE_TEST_HIDDEN") && getenv("SSNE_TEST_HAND_GRENADE");
    return enabled;
}

bool hand_grenade_pickup_proxy(uint32_t proxy, bool imported_pickup) {
    if (!proxy) return false;
    for (const auto actor : g_authored_hand_grenade_pickups) {
        if (!is_authored_hand_grenade_pickup(actor) || mem_read32(actor + 0xCCu) != proxy) continue;
        if (trace_hand_grenade_pickup() && g_hand_grenade_pickup_draw_traces.insert(actor).second)
            log_message("[hand-grenade-pickup] draw object=" + std::to_string(actor) +
                " model=" + (imported_pickup ? "ss2-pickup" : "ss2-projectile"));
        return true;
    }
    return false;
}

void hle_player_accept_pickup(PPCContext& context) {
    const auto pickup = context.r[5];
    if (context.r[4] != kHandGrenadePickupType || !is_authored_hand_grenade_pickup(pickup)) {
        ssne_call_original(context, kPlayerAcceptPickup, g_player_accept_pickup);
        return;
    }

    const auto player = context.r[3];
    context.r[3] = 0;
    const bool network = g_netplay_active.load();
    if (!(hand_grenade_policy(network) & 1u) || (network && (!g_authoritative_gameplay || replica_simulation())) ||
        !native_jump_actor(player) || !native_jump_eligible(player))
        return;

    const auto slot = mem_read32(player + 0x17Cu);
    if (slot >= g_hand_grenade_coop.size() ||
        (network && (slot >= native_party_capacity() || !g_hand_grenade_coop[slot].owner ||
                     native_party_pickup_value(pickup, slot))))
        return;

    auto& inventory = network ? g_hand_grenade_coop[slot] : g_hand_grenade_solo;
    const int before = inventory.remaining;
    if (before >= kHandGrenadePickupLimit) {
        if (trace_hand_grenade_pickup()) {
            auto& traced = g_hand_grenade_pickup_full_traces[pickup];
            if (!(traced & (1u << slot))) {
                traced |= 1u << slot;
                log_message("[hand-grenade-pickup] rejected object=" + std::to_string(pickup) +
                    " slot=" + std::to_string(slot) + " reason=full");
            }
        }
        return;
    }

    inventory.remaining = std::min(before + kHandGrenadePickupAmount, kHandGrenadePickupLimit);
    const int local = network ? netplay_local_player() : g_kbm_port.load();
    if (int(slot) == local) g_hand_grenade_hud.store(inventory.remaining, std::memory_order_relaxed);

    play_native_weapon_pickup_sound(context, player);
    context.r[3] = 1;
    if (trace_hand_grenade_pickup())
        log_message("[hand-grenade-pickup] collected object=" + std::to_string(pickup) +
            " slot=" + std::to_string(slot) + " before=" + std::to_string(before) +
            " after=" + std::to_string(inventory.remaining));
}

void hle_hand_grenade_pickup_single_owner(PPCContext& context) {
    if (g_netplay_active && mem_read32(context.r[13] - 0x69D4u) == 1 &&
        is_authored_hand_grenade_pickup(context.r[3])) {
        // Use the ordinary campaign weapon object's per-player ownership.
        context.r[3] = 0;
        return;
    }
    ssne_call_original(context, kCustomPickupSingleOwner, g_custom_pickup_single_owner);
}

void hle_hand_grenade_pickup_update(PPCContext& context) {
    const auto pickup = context.r[3];
    if (!is_authored_hand_grenade_pickup(pickup) || replica_simulation()) {
        ssne_call_original(context, kPickupUpdate, g_pickup_update);
        return;
    }

    const auto show_pickup = [&](bool visible) {
        auto call = context;
        call.r[3] = pickup;
        call.r[4] = visible;
        call.r[5] = 0;
        ssne_call(call, kPickupSetVisible);
    };
    if (!(hand_grenade_policy(g_netplay_active.load()) & 1u)) {
        if (g_hidden_hand_grenade_pickups.insert(pickup).second && trace_hand_grenade_pickup())
            log_message("[hand-grenade-pickup] hidden object=" + std::to_string(pickup));
        if (mem_read32(pickup + 0x128u)) show_pickup(false);
        return;
    }
    if (g_hidden_hand_grenade_pickups.erase(pickup) && !mem_read32(pickup + 0x104u) &&
        (mem_read32(pickup + 0x108u) & 0x20000000u))
        show_pickup(true);
    ssne_call_original(context, kPickupUpdate, g_pickup_update);
}

void install_hand_grenade_pickups() {
    if (mem_read32(kPlayerAcceptPickup) != 0x9421FFB8u ||
        mem_read32(kCustomPickupSingleOwner) != 0x38600001u ||
        mem_read32(kCustomPickupSingleOwner + 4) != 0x4E800020u ||
        mem_read32(kPickupUpdate) != 0x9421FF48u ||
        mem_read32(kPickupSetVisible) != 0x9421FFF0u)
        return;
    const auto* accept = ssne_find_func(kPlayerAcceptPickup);
    const auto* single_owner = ssne_find_func(kCustomPickupSingleOwner);
    const auto* update = ssne_find_func(kPickupUpdate);
    if (!accept || !single_owner || !update || !ssne_find_func(kPickupSetVisible)) return;
    g_player_accept_pickup = accept->func;
    g_custom_pickup_single_owner = single_owner->func;
    g_pickup_update = update->func;
    ssne_install_hook(accept->address, hle_player_accept_pickup);
    ssne_install_hook(single_owner->address, hle_hand_grenade_pickup_single_owner);
    ssne_install_hook(update->address, hle_hand_grenade_pickup_update);

    observe_native_entities([](const NativeEntityNotice& notice) {
        switch (notice.event) {
        case NativeEntityNotice::Event::CreatedPickup:
            if (is_authored_hand_grenade_pickup(notice.object))
                g_authored_hand_grenade_pickups.insert(notice.object);
            break;
        case NativeEntityNotice::Event::Spawned:
            if (trace_hand_grenade_pickup() && is_authored_hand_grenade_pickup(notice.object))
                log_message("[hand-grenade-pickup] placed object=" + std::to_string(notice.object) +
                    " x=" + std::to_string(notice.spawn_position[0]) + " y=" + std::to_string(notice.spawn_position[1]) +
                    " z=" + std::to_string(notice.spawn_position[2]));
            break;
        case NativeEntityNotice::Event::Removing:
            g_hidden_hand_grenade_pickups.erase(notice.object);
            g_authored_hand_grenade_pickups.erase(notice.object);
            g_hand_grenade_pickup_draw_traces.erase(notice.object);
            g_hand_grenade_pickup_full_traces.erase(notice.object);
            break;
        case NativeEntityNotice::Event::LevelExit:
            g_hidden_hand_grenade_pickups.clear();
            g_authored_hand_grenade_pickups.clear();
            g_hand_grenade_pickup_draw_traces.clear();
            g_hand_grenade_pickup_full_traces.clear();
            break;
        default:
            break;
        }
    });
}

