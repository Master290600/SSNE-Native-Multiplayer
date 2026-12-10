// Original flame factory state and the two visual subsections of 800D810C.
// Included inside the native effect anonymous namespace.
std::deque<NativeWeaponEmitter> emitters;
uint64_t emitter_sequence=0;
std::array<PPCFunc,3> original_emitters{};
constexpr std::array<uint32_t,3> emitter_factories{0x800D902Cu,0x800D9490u,0x800D94E8u};
constexpr std::array<unsigned,17> emitter_offsets{4,8,12,16,20,24,28,32,36,40,44,48,64,68,72,76,80};
// The PAL weapon creates an owner/world pair on every simulation step.
// Keep original collisions on all steps, but draw at the retail cadence.
struct GasCadence {
    uint32_t gun=0,mode=0;
    double until_sample=0.;
    std::chrono::steady_clock::time_point last_step{};
    bool world_sample_pending=false,visible=true;
};
std::array<GasCadence,8> gas_cadence{};

bool retain_gas_visual(PPCContext& context,uint32_t actor,uint32_t gun,unsigned mode,bool owner) {
    const auto mask=mem_read32(actor+0x16C);
    if (!std::has_single_bit(mask) || mask>0x80) return true;
    auto& cadence=gas_cadence[std::countr_zero(mask)];
    const double dt=context.ps0[30]; // 80054C00 copies its elapsed seconds from f2 to f30.
    if (!(dt>0. && dt<=.1)) return true;
    if (owner && cadence.world_sample_pending && cadence.gun==gun && cadence.mode==mode) {
        cadence.world_sample_pending=false;
        return cadence.visible;
    }

    constexpr double interval=1./60.;
    const auto now=std::chrono::steady_clock::now();
    if (cadence.gun!=gun || cadence.mode!=mode || now-cadence.last_step>std::chrono::milliseconds(100) ||
        dt>=interval*.97) {
        cadence.until_sample=interval;
        cadence.visible=true;
    } else {
        cadence.until_sample-=dt;
        cadence.visible=cadence.until_sample<=0.;
        if (cadence.visible) cadence.until_sample+=interval;
    }
    cadence.gun=gun;
    cadence.mode=mode;
    cadence.last_step=now;
    cadence.world_sample_pending=!owner;
    return cadence.visible;
}

bool emitter_event_valid(const NativeWeaponEmitter& e,std::string& error){
    if(e.tags[0]>2 || e.tags[1]>=12 || e.tags[3]>1 || e.tags[4]>1){error="Invalid native flame particle tags";return false;}
    for(auto value:e.values)if(!std::isfinite(value) || std::abs(value)>1000000.f){error="Invalid native flame particle value";return false;}
    if(e.values[12]<0 || e.values[12]>10000 || e.values[13]<0 || e.values[14]<=0 || e.values[14]>60 || e.values[13]>e.values[14] || std::abs(e.values[16])>1){error="Invalid native flame particle lifetime/scale";return false;}
    return true;
}
bool emitter_list_valid(uint32_t head,uint32_t count,unsigned size,unsigned next,std::string& error){
    std::set<uint32_t> seen;uint32_t previous=0,node=mem_read32(head);
    while(node){if(!readable(node,size) || !seen.insert(node).second || seen.size()>32768 || mem_read32(node+next+4)!=previous){error="Invalid native flame visual list";return false;}previous=node;node=mem_read32(node+next);}
    if(seen.size()!=mem_read32(count)){error="Native flame visual count differs";return false;}return true;
}
bool emitter_lists_valid(const PPCContext& c,std::string& error){
    return emitter_list_valid(c.r[13]-0x5F9C,c.r[13]-0x5F98,0x68,0x60,error) &&
           emitter_list_valid(c.r[13]-0x5FA4,c.r[13]-0x5FA0,0x68,0x60,error) &&
           emitter_list_valid(0x8028BD5C,0x8028BD60,0x14,0xC,error) &&
           emitter_list_valid(0x8028BD54,0x8028BD58,0x14,0xC,error);
}
// GasGun derives inherited velocity from two frame positions. Walking moves
// in 10 ms physics steps, so dividing by a shorter frame interval alternates
// between zero and exaggerated strafe velocity. Use the walking integrator's
// horizontal velocity on fast frames. Original aim and vertical velocity
// still come from the factory's inputs.
class ScopedGasLaunchVelocity {
    uint32_t vector_ = 0;
    std::array<uint32_t,2> saved_{};
public:
    ScopedGasLaunchVelocity(const PPCContext& context, uint32_t actor, uint32_t gun) {
        constexpr double retail_step = 1. / 60.;
        constexpr auto influence_address = 0x801FAD98u;
        const double seconds = context.ps0[30];
        const auto vector = context.r[5];
        if (!actor || !(seconds > 0. && seconds < retail_step * .97) || !readable(vector, 12) ||
            mem_read32(influence_address) != f2u(.6f)) return;

        const auto state = native_party_movement_state(actor);
        if (!state || state->phase != 0 || !state->grounded || state->sliding ||
            state->pending_jump) return;

        std::array<float,2> corrected{};
        for (unsigned i = 0; i < corrected.size(); ++i) {
            const auto offset = i * 8; // horizontal X/Z
            saved_[i] = mem_read32(vector + offset);
            const float launch = u2f(saved_[i]);
            const float inherited = u2f(mem_read32(gun + 0x1A4 + offset));
            if (!std::isfinite(launch) || std::abs(launch) > 160.f ||
                !std::isfinite(inherited) || std::abs(inherited) > 160.f) return;
            corrected[i] = launch + .6f * (state->velocity[2 * i] - inherited);
        }
        vector_ = vector;
        for (unsigned i = 0; i < corrected.size(); ++i)
            mem_write32(vector_ + i * 8, f2u(corrected[i]));
    }

    ~ScopedGasLaunchVelocity() {
        if (vector_)
            for (unsigned i = 0; i < saved_.size(); ++i)
                mem_write32(vector_ + i * 8, saved_[i]);
    }
    ScopedGasLaunchVelocity(const ScopedGasLaunchVelocity&) = delete;
    ScopedGasLaunchVelocity& operator=(const ScopedGasLaunchVelocity&) = delete;
};

template<unsigned Mode>void emitter_factory_hook(PPCContext& c){
    constexpr std::array<uint32_t,3> owners{0x80054F48u,0x80054FB4u,0x80055020u};
    constexpr std::array<uint32_t,3> world{0x80054F24u,0x80054F94u,0x80055000u};
    const bool owner=c.lr==owners[Mode];
    const auto gun=c.r[31];
    const bool direct=!presenting && (owner || c.lr==world[Mode]) && c.r[3]<12 && readable(gun,0x248);
    const auto actor=direct?mem_read32(gun+0x1D4):0u;
    const bool weapon_puff=readable(actor,0x790) && mem_read32(actor+0x48)==0x802121E8u &&
        (mem_read32(actor+0x4BC+7*24)==gun || mem_read32(actor+0x4C0+7*24)==gun);
    const bool visible=!weapon_puff || retain_gas_visual(c,actor,gun,Mode,owner);
    NativeWeaponEmitter e;e.tags={Mode,c.r[3],c.r[7],0,0};
    const auto before=weapon_puff?mem_read32(c.r[13]-0x5F98):0;
    // The factory reads r7 only to set the model's view mask.
    if (!visible) c.r[7]=0;
    {
        const ScopedGasLaunchVelocity velocity(c,weapon_puff?actor:0,gun);
        ssne_call_original(c,emitter_factories[Mode],original_emitters[Mode]);
    }
    if(!weapon_puff || c.r[3]!=1 || mem_read32(c.r[13]-0x5F98)!=before+1)return;
    const auto node=mem_read32(c.r[13]-0x5F9C);
    if(!readable(node,0x68) || mem_read32(node)!=Mode || mem_read32(node+0x54)!=e.tags[1])return;
    static const bool trace=getenv("SSNE_TEST_HIDDEN") && getenv("SSNE_TEST_GAS_CADENCE");
    if (trace && owner) {
        static unsigned samples=0,rendered=0;
        rendered+=visible;
        if (++samples%120==0) {
            log_message("[gas-cadence] owner_allocated=120 exposed="+std::to_string(rendered)+
                        " latest_dt="+std::to_string(c.ps0[30]));
            rendered=0;
        }
    }
    if (!visible || !authoritative) return;
    e.tags[4]=mem_read32(node+0x5C);e.tags[3]=e.tags[4]?mem_read32(node+0x34):0;
    for(unsigned i=0;i<e.values.size();++i)e.values[i]=(!e.tags[4] && i>=6 && i<12)?0.f:u2f(mem_read32(node+emitter_offsets[i]));
    std::string error;if(!emitter_event_valid(e,error)){log_message("[coop-flame-rejected] "+error);return;}
    std::lock_guard lock(effect_mutex);e.sequence=++emitter_sequence;retain_native_event(emitters,e);
    if(getenv("SSNE_TEST_HIDDEN") && getenv("SSNE_COOP_TRACE_LIFETIMES"))log_message("[coop-flame-host] sequence="+std::to_string(e.sequence)+" mode="+std::to_string(Mode)+" collision="+std::to_string(e.tags[4])+" active="+std::to_string(before+1));
}
#include "native_gas_motion.inc"
bool install_native_emitter_capture(std::string& error){
    for(const auto [address,signature]:{std::pair{0x800D902Cu,0x9421FEE8u},std::pair{0x800D9490u,0x9421FFF0u},std::pair{0x800D94E8u,0x9421FFF0u},std::pair{0x800D98B8u,0x9421FFF0u},std::pair{0x800D9A8Cu,0x9421FFF8u},std::pair{0x800DB040u,0x9421FFD0u}})
        if(!ssne_find_func(address) || mem_read32(address)!=signature){error="Native flame visual lifecycle unavailable";return false;}
    if(!original_emitters[0]){for(unsigned i=0;i<3;++i)original_emitters[i]=ssne_find_func(emitter_factories[i])->func;
        ssne_install_hook(emitter_factories[0],emitter_factory_hook<0>);ssne_install_hook(emitter_factories[1],emitter_factory_hook<1>);ssne_install_hook(emitter_factories[2],emitter_factory_hook<2>);}
    install_gas_motion();
    static const auto gas_level_notices=observe_native_entities([](const NativeEntityNotice& notice){
        if (notice.event==NativeEntityNotice::Event::LevelExit) {
            gas_cadence={};
        }
    });
    (void)gas_level_notices;
    return true;
}
struct OwnerGasStream {
    uint64_t epoch=0, producer=0;
    uint32_t actor=0, mask=0, mode=0;
    double next=0;
    std::array<float,3> previous{};
    uint32_t newborn=0, proxy=0;
};
OwnerGasStream owner_gas;

void render_owner_gas(PPCContext& context,uint32_t actor,uint64_t epoch,bool firing,double now){
    if(!firing){owner_gas.next=0;return;}
    if(authoritative || !context_ok(context) || !readable(actor,0x790) ||
       mem_read32(actor+0x17C)!=unsigned(netplay_local_player()) ||
       mem_read32(actor+0x5DC)!=7 || mem_read32(actor+0x48)!=0x802121E8u)return;
    const auto gun=mem_read32(actor+0x4BC+7*24),mask=mem_read32(actor+0x16C);
    if(!readable(gun,0x264) || mem_read32(gun+0xC)!=0x801FADA8u ||
       mem_read32(gun+0x1D4)!=actor || !mask || (mask&(mask-1)) ||
       mem_read32(actor+0x170)!=~(mask|0x80000000u))return;
    const auto mode=mem_read32(gun+0x1E0),marker=mem_read32(gun+0x20C);
    if(mode>=3 || marker>=256 || !readable(mem_read32(gun),0x38) ||
       !readable(mem_read32(gun+0x28),0x44) ||
       mem_read32(0x801FADA8u+0x74)!=0x800044BCu)return;
    constexpr double interval=1./60.; // One puff per PAL simulation tick per view.
    const bool resume=owner_gas.actor==actor && owner_gas.epoch==epoch &&
        owner_gas.producer==producer_epoch && owner_gas.mode==mode &&
        owner_gas.next>0 && now-owner_gas.next<.1;
    Scratch scratch(context);PresentationScope presentation;
    auto call=context;call.msr&=~0x8000u;call.r[1]-=0x240;
    mem_write32(call.r[1],context.r[1]);
    const auto matrix=call.r[1]+0xA0,position=call.r[1]+0xE0,velocity=position+12;
    call.r[3]=gun;call.r[4]=marker;call.r[5]=matrix;
    ssne_call(call,0x800044BCu);
    std::array<float,3> muzzle{};
    for(unsigned axis=0;axis<3;++axis){
        muzzle[axis]=u2f(mem_read32(matrix+16*axis+12));
        const auto speed=u2f(mem_read32(matrix+16*axis+8))*u2f(mem_read32(context.r[13]-0x7C88))+
            u2f(mem_read32(gun+0x1A4+4*axis))*u2f(mem_read32(0x801FAD98u));
        if(!std::isfinite(muzzle[axis]) || !std::isfinite(speed) || std::abs(speed)>10000)return;
        mem_write32(velocity+4*axis,f2u(speed));
        mem_write32(position+4*axis,f2u(muzzle[axis]));
    }
    if(resume && now<owner_gas.next){
        // Some refreshes fall between PAL ticks. Keep only the newest sprite
        // touching the displayed nozzle until the next puff. Its simulation
        // position is kept in world space, including when the trigger lifts.
        const auto puff=owner_gas.newborn;
        if(readable(puff,0x68) && owner_gas.proxy && mem_read32(puff+0x3C)==owner_gas.proxy &&
           mem_read32(puff)==mode && u2f(mem_read32(puff+0x44))<.1f){
            std::array<uint32_t,3> world{};
            for(unsigned i=0;i<3;++i)world[i]=mem_read32(puff+4+i*4);
            call.r[3]=puff;call.r[4]=position;ssne_call(call,0x800D99FCu);
            for(unsigned i=0;i<3;++i)mem_write32(puff+4+i*4,world[i]);
        }
        return;
    }
    // Keep the native ray query, contact normal and floor-flame handling.
    // PAL 8007E9B8 consults this switch before it can enqueue an actor hit.
    // The local visual never runs the weapon attack, consumes ammo or creates
    // a gameplay message. The shared emitter bookkeeping is borrowed only for
    // this synchronous call; flyaway sprites have their own position/velocity.
    const auto index=mem_read32(gun+0x244)<12?mem_read32(gun+0x244):0u;
    const auto shared=0x8028BB44u+index*0x2Cu,hit_gate=context.r[13]-0x7B40;
    std::array<uint8_t,0x2C> prior{};
    std::memcpy(prior.data(),host_ptr(shared),prior.size());
    const auto saved_gate=mem_read32(hit_gate);
    mem_write32(hit_gate,0);
    const auto first=resume?owner_gas.next:now;
    double emit=first;
    uint32_t newborn=0;
    for(;emit<=now;emit+=interval){
        const bool newest=emit+interval>now;
        const float fraction=newest?1.f:float((emit-first+interval)/(now-first+interval));
        for(unsigned axis=0;axis<3;++axis){
            const auto coordinate=resume?std::lerp(owner_gas.previous[axis],muzzle[axis],fraction):muzzle[axis];
            mem_write32(position+4*axis,f2u(coordinate));
        }
        call.r[3]=index;call.r[4]=position;call.r[5]=velocity;call.r[6]=1;call.r[7]=mask;call.r[8]=0x80;
        call.ps0[1]=call.ps1[1]=u2f(mem_read32(context.r[13]-0x7C84));
        call.ps0[2]=call.ps1[2]=u2f(mem_read32(context.r[13]-0x7C80));
        ssne_call(call,emitter_factories[mode]);
        if(call.r[3]!=1)continue;
        newborn=mem_read32(context.r[13]-0x5F9C);
        // The factory allocates the sprite; its first native update selects
        // the correct atlas cell and render transform, even at age zero.
        call.r[3]=newborn;
        call.ps0[1]=call.ps1[1]=newest?0.f:float(now-emit);
        ssne_call(call,0x800D9A8Cu);
    }
    mem_write32(hit_gate,saved_gate);
    std::memcpy(host_ptr(shared),prior.data(),prior.size());
    owner_gas={epoch,producer_epoch,actor,mask,mode,emit,muzzle,newborn,newborn?mem_read32(newborn+0x3C):0};
}
bool replay_native_emitter(PPCContext& context,const NativeWeaponEmitter& e,std::string& error){
    if(!context_ok(context) || !emitter_event_valid(e,error) || !emitter_lists_valid(context,error)){if(error.empty())error="Native flame context unavailable";return false;}
    // 80054F44, 80054FB0 and 8005501C pass the owner's exclusive view
    // mask. Its presentation was generated from local input. The companion
    // world-view event and all other players' streams are still replayed.
    if(owner_gas.mask && owner_gas.producer==producer_epoch && e.tags[2]==owner_gas.mask)return true;
    Scratch scratch(context);auto call=context;call.msr&=~0x8000u;call.r[1]-=0x200;mem_write32(call.r[1],context.r[1]);
    for(unsigned i=0;i<6;++i)mem_write32(call.r[1]+0x80+i*4,f2u(e.values[i]));
    call.r[3]=e.tags[1];call.r[4]=call.r[1]+0x80;call.r[5]=call.r[1]+0x8C;
    // r6=0 bypasses the original collision query and 8007E9B8 gameplay hit.
    // Apply the finalized host collision fields after native visual allocation.
    call.r[6]=0;call.r[7]=e.tags[2];call.r[8]=0x80;
    call.ps0[1]=call.ps1[1]=e.values[14];call.ps0[2]=call.ps1[2]=e.values[12];
    const auto before=mem_read32(context.r[13]-0x5F98);
    PresentationScope presentation;ssne_call(call,emitter_factories[e.tags[0]]);
    const auto node=mem_read32(context.r[13]-0x5F9C);
    if(call.r[3]!=1 || mem_read32(context.r[13]-0x5F98)!=before+1 || !readable(node,0x68)){
        error="Original flame factory did not allocate particle";return false;
    }
    for(unsigned i=0;i<e.values.size();++i)mem_write32(node+emitter_offsets[i],f2u(e.values[i]));
    mem_write32(node+0x34,e.tags[3]);mem_write32(node+0x5C,e.tags[4]);
    if(!emitter_lists_valid(context,error))return false;
    if(getenv("SSNE_TEST_HIDDEN") && getenv("SSNE_COOP_TRACE_LIFETIMES"))log_message("[coop-flame-client] sequence="+std::to_string(e.sequence)+" mode="+std::to_string(e.tags[0])+" active="+std::to_string(before+1)+" damage_calls="+std::to_string(presentation_damage_calls));
    return true;
}
// The exact list recycling used by 800D810C; native nodes/resources stay owned
// by the original pools. This contains no actor query or gameplay dispatch.
void recycle_emitter_node(uint32_t node,uint32_t active,uint32_t free,unsigned next){
    const auto following=mem_read32(node+next),previous=mem_read32(node+next+4);
    if(previous)mem_write32(previous+next,following);else mem_write32(active,following);
    if(following)mem_write32(following+next+4,previous);
    mem_write32(active+4,mem_read32(active+4)-1);
    const auto first=mem_read32(free);mem_write32(node+next,first);mem_write32(node+next+4,0);
    if(first)mem_write32(first+next+4,node);mem_write32(free,node);mem_write32(free+4,mem_read32(free+4)+1);
}
bool update_native_emitters(PPCContext& context,float seconds,std::string& error){
    if(!emitter_lists_valid(context,error))return false;
    Scratch scratch(context);auto call=context;call.msr&=~0x8000u;call.r[1]-=0x200;mem_write32(call.r[1],context.r[1]);
    PresentationScope presentation;
    for(auto node=mem_read32(context.r[13]-0x5F9C);node;){
        const auto next=mem_read32(node+0x60);const auto age=u2f(mem_read32(node+0x44)),limit=u2f(mem_read32(node+0x48));
        if(!std::isfinite(age) || !std::isfinite(limit) || mem_read32(node)>2){error="Invalid live native flame particle";return false;}
        call.r[3]=node;call.ps0[1]=call.ps1[1]=seconds;
        if(float(age+seconds)>limit){ssne_call(call,0x800D98B8);recycle_emitter_node(node,context.r[13]-0x5F9C,context.r[13]-0x5FA4,0x60);}
        else ssne_call(call,0x800D9A8C);
        node=next;
    }
    // 800D9AE4 may create a native ground flame through 800D857C. Update and
    // retire those original sprites, preserving the pool availability counter.
    call.gqr[6]=0x02050205;call.gqr[7]=0x03050305;
    for(auto node=mem_read32(0x8028BD5C);node;){const auto next=mem_read32(node+0xC);call.r[3]=node;call.ps0[1]=call.ps1[1]=seconds;ssne_call(call,0x800DB040);
        if(!call.r[3]){recycle_emitter_node(node,0x8028BD5C,0x8028BD54,0xC);mem_write32(0x8028BD68,mem_read32(0x8028BD68)+1);}node=next;
    }
    return emitter_lists_valid(context,error);
}
