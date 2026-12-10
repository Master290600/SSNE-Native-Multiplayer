// The original PAL airborne puffs apply this drag once per simulation update.
// Keep the original particle routines, while making drag depend on elapsed time.
constexpr uint32_t gas_motion_dispatch = 0x800D9A8Cu;
constexpr uint32_t gas_drag_address = 0x802DAA98u;
constexpr uint32_t gas_original_drag = 0x3F7D70A4u;
PPCFunc original_gas_motion = nullptr;

void gas_motion_step(PPCContext& context) {
    const auto seconds = context.ps0[1];
    constexpr double reference_step = 1. / 60.;
    if (!(seconds > 0. && seconds < reference_step) ||
        context.r[13] - 0x7808u != gas_drag_address ||
        mem_read32(gas_drag_address) != gas_original_drag ||
        !readable(context.r[3], 0x68) || mem_read32(context.r[3]) > 2) {
        ssne_call_original(context, gas_motion_dispatch, original_gas_motion);
        return;
    }

    // All puffs in a simulation step normally share the same duration.
    static double previous_seconds = 0.;
    static uint32_t step_drag = gas_original_drag;
    if (seconds != previous_seconds) {
        const double drag = u2f(gas_original_drag);
        step_drag = f2u(float(std::pow(drag, seconds / reference_step)));
        previous_seconds = seconds;
    }
    struct RestoreDrag {
        ~RestoreDrag() { mem_write32(gas_drag_address, gas_original_drag); }
    } restore;
    // The three PAL primary-puff movement routines are the only readers of
    // this SDA word. The original guest call is synchronous on the game thread.
    mem_write32(gas_drag_address, step_drag);
    ssne_call_original(context, gas_motion_dispatch, original_gas_motion);
}

void install_gas_motion() {
    const auto* function = ssne_find_func(gas_motion_dispatch);
    const auto previous = *ssne_hook_slot(function->address);
    if (previous != gas_motion_step) {
        original_gas_motion = previous ? previous : function->func;
        ssne_install_hook(function->address, gas_motion_step);
    }
}

