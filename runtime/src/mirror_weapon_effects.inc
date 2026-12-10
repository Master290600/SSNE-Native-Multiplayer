// Camera-local effects follow the fixed first-person weapon. A beam has two
// coordinate spaces: move its muzzle end while holding its world end in place.
using MirrorWeaponVector = std::array<float, 3>;

float mirror_weapon_dot(const MirrorWeaponVector& a, const MirrorWeaponVector& b) {
    return a[0]*b[0]+a[1]*b[1]+a[2]*b[2];
}

MirrorWeaponVector mirror_weapon_vector(uint32_t address, unsigned stride=4) {
    return {u2f(mem_read32(address)),u2f(mem_read32(address+stride)),
            u2f(mem_read32(address+stride*2))};
}

MirrorWeaponVector mirror_weapon_difference(const MirrorWeaponVector& a,
                                            const MirrorWeaponVector& b) {
    return {a[0]-b[0],a[1]-b[1],a[2]-b[2]};
}

// Only shotgun/minigun muzzle effects and the launch segment of these
// player projectiles belong to the first-person weapon. Their impact effects
// and the projectiles of other actors always use the world projection.
struct WeaponLaunchLayout {
    uint32_t type;
    unsigned body_offset, trail_offset;
};

constexpr WeaponLaunchLayout kWeaponLaunchLayouts[] = {
    {0x801FEB30u, 0xCC, 0x130}, // Grenade, timed.
    {0x802000C8u, 0xCC, 0x13C}, // Grenade, adhesive.
    {0x80201AF0u, 0xCC, 0x140}, // Grenade, cluster.
    {0x80200598u, 0xCC, 0},     // Sirian alternate, owner sphere.
    {0x801FF860u, 0,    0x124}, // Minigun alternate stream.
    {0x801FD0B0u, 0x128,0},     // Cannonball.
};
constexpr uint32_t kSirianSphere = 0x80200598u;
constexpr float kLaunchFadeEnd = 8.f;

struct WeaponLaunch {
    const WeaponLaunchLayout* layout;
    uint32_t owner;
    MirrorWeaponVector start;
    double launch_time;
    std::optional<MirrorWeaponVector> muzzle_shift;
};

thread_local std::unordered_map<uint32_t,WeaponLaunch> g_weapon_launches;
thread_local std::unordered_map<uint32_t,uint32_t> g_owner_muzzle_smoke;

constexpr uint32_t kMuzzleSmokeClass=0x80216D48u;
PPCFunc g_muzzle_smoke_create_original=nullptr;
PPCFunc g_muzzle_smoke_release_original=nullptr;

void hle_weapon_muzzle_smoke_create(PPCContext& ctx) {
    // The global particle manager also spawns world smoke of the same class.
    // Attribute only the two verified first-person firing call sites.
    const bool shotgun=ctx.lr==0x8005FAA4u;
    const bool grenade=ctx.lr==0x80055694u;
    const auto weapon=shotgun?ctx.r[30]:ctx.r[31];
    uint32_t actor=0;
    if((shotgun || grenade) && ctx.r[4]==0x40 && ctx.r[5]==weapon+0x180 &&
       held_pistol_readable(weapon,0x1D8) &&
       mem_read32(weapon+0xC)==(shotgun?0x801FC2D0u:0x801FAFF0u)) {
        const auto owner=mem_read32(weapon+0x1D4);
        if(held_pistol_readable(owner,0x790) && mem_read32(owner+0x48)==0x802121E8u)
            actor=owner;
    }
    ssne_call_original(ctx,0x800CE060u,g_muzzle_smoke_create_original);
    const auto effect=ctx.r[3];
    if(actor && held_pistol_readable(effect,0x34) && mem_read32(effect+0x1C)==kMuzzleSmokeClass) {
        const auto proxy=mem_read32(effect+0x30);
        if(proxy)g_owner_muzzle_smoke.insert_or_assign(proxy,actor);
    }
}

void hle_weapon_muzzle_smoke_release(PPCContext& ctx) {
    if(held_pistol_readable(ctx.r[3],0x34))
        g_owner_muzzle_smoke.erase(mem_read32(ctx.r[3]+0x30));
    ssne_call_original(ctx,0x800E68B4u,g_muzzle_smoke_release_original);
}

void install_weapon_muzzle_smoke() {
    const auto* create=ssne_find_func(0x800CE060u);
    const auto* release=ssne_find_func(0x800E68B4u);
    if(!create || !release || mem_read32(create->address)!=0x9421FFE0u ||
       mem_read32(release->address)!=0x9421FFF0u)return;
    const auto previous_create=*ssne_hook_slot(create->address);
    const auto previous_release=*ssne_hook_slot(release->address);
    if(previous_create==hle_weapon_muzzle_smoke_create || previous_release==hle_weapon_muzzle_smoke_release)return;
    g_muzzle_smoke_create_original=previous_create?previous_create:create->func;
    g_muzzle_smoke_release_original=previous_release?previous_release:release->func;
    ssne_install_hook(create->address,hle_weapon_muzzle_smoke_create);
    ssne_install_hook(release->address,hle_weapon_muzzle_smoke_release);
}

void observe_weapon_launch(const NativeEntityNotice& notice) {
    using Event=NativeEntityNotice::Event;
    if(notice.event==Event::LevelExit) {
        g_weapon_launches.clear();
        g_owner_muzzle_smoke.clear();
        return;
    }
    const auto object=notice.object;
    if(notice.event==Event::Removing) {
        g_weapon_launches.erase(object);
        return;
    }
    if(notice.event!=Event::Registered || !held_pistol_readable(object,0xCC))return;
    const auto type=mem_read32(object+0x48);
    const auto layout=std::find_if(std::begin(kWeaponLaunchLayouts),std::end(kWeaponLaunchLayouts),
                                  [type](const auto& entry){return entry.type==type;});
    if(layout==std::end(kWeaponLaunchLayouts))return;
    const auto owner=mem_read32(object+0xC8);
    if(!held_pistol_readable(owner,0x790) || mem_read32(owner+0x48)!=0x802121E8u)return;
    g_weapon_launches.insert_or_assign(object,
        WeaponLaunch{layout,owner,mirror_weapon_vector(object+0x20),game_time(),{}});
}

// Keep the sphere's lateral muzzle offset in world coordinates once fired.
void remember_sirian_muzzle(WeaponLaunch& launch,const MirrorWeaponVector& position) {
    const auto yaw=u2f(mem_read32(launch.owner+0x290));
    const MirrorWeaponVector right{std::cos(yaw),0.f,-std::sin(yaw)};
    const auto side=mirror_weapon_dot(
        mirror_weapon_difference(position,mirror_weapon_vector(launch.owner+0x20)),right);
    if(std::abs(side)<2.f)launch.muzzle_shift=MirrorWeaponVector{-2.f*side*right[0],0.f,-2.f*side*right[2]};
}

struct WeaponLaunchProxy {
    uint32_t proxy;
    MirrorWeaponVector start;
    float weight;
    std::optional<MirrorWeaponVector> muzzle_shift;
};

bool weapon_effect_matrix_proxy(uint32_t proxy) {
    if(!held_pistol_readable(proxy,0x34))return false;
    const auto vtable=mem_read32(proxy);
    return held_pistol_readable(vtable,0x30) && mem_read32(vtable+0x2C)==0x8013E954u;
}

struct FirstPersonWeaponEffects {
    uint32_t actor=0;
    std::vector<uint32_t> attachments;
    std::array<uint32_t,4> sirian_layers{};
    std::array<uint32_t,2> raptors{};
    std::vector<WeaponLaunchProxy> launch_proxies;

    void add(uint32_t proxy) {
        if(proxy)attachments.push_back(proxy);
    }

    bool attached(uint32_t proxy) const {
        if(std::find(attachments.begin(),attachments.end(),proxy)!=attachments.end())return true;
        const auto smoke=g_owner_muzzle_smoke.find(proxy);
        // The entire owner casing is decorative, including after ejection.
        return (smoke!=g_owner_muzzle_smoke.end() && smoke->second==actor) ||
               native_owner_casing_age(proxy,actor).has_value() ||
               replica_owns_sirian_charge_effect(proxy,actor);
    }
};

thread_local const FirstPersonWeaponEffects* g_first_person_weapon_effects=nullptr;

class FirstPersonWeaponProxiesScope {
public:
    explicit FirstPersonWeaponProxiesScope(uint32_t actor)
        : previous_(g_first_person_weapon_effects), previous_gas_(g_mirrored_gas_view) {
        g_first_person_weapon_effects=nullptr;
        g_mirrored_gas_view=nullptr;
        if(!actor)return;

        effects_.actor=actor;
        g_first_person_weapon_effects=&effects_;
        const auto mask=mem_read32(actor+0x16C);
        if(mask && mask<=0x80 && !(mask&(mask-1))) {
            gas_.mask=mask;
            g_mirrored_gas_view=&gas_;
        }

        const auto slot=mem_read32(actor+0x5DC);
        if(slot>=12)return;
        for(unsigned hand=0;hand<2;++hand) {
            const auto weapon=mem_read32(actor+0x4BC+24u*slot+4u*hand);
            if(!held_pistol_readable(weapon,0x1D8) || mem_read32(weapon+0x1D4)!=actor)continue;
            const auto type=mem_read32(weapon+0xC);
            if(slot==3 && type==0x801FC2D0u && held_pistol_readable(weapon,0x240)) {
                // Both barrels' muzzle proxies and the shared firing flash.
                for(unsigned offset:{0x228u,0x22Cu,0x230u,0x234u,0x23Cu})
                    effects_.add(mem_read32(weapon+offset));
            }
            if(slot==4 && type==0x801FB598u && held_pistol_readable(weapon,0x258)) {
                const auto muzzle=mem_read32(weapon+0x22C);
                // This emitter is owned by the weapon even when the native
                // smoke proxy has the default all-views mask.
                if(weapon_effect_matrix_proxy(muzzle))effects_.add(muzzle);
                effects_.add(mem_read32(weapon+0x240));
                effects_.add(mem_read32(weapon+0x254));
            }
            if(slot==10 && type==0x801FA880u && held_pistol_readable(weapon,0x23C)) {
                // The cannon stores its two muzzle-smoke proxies inline.
                effects_.add(mem_read32(weapon+0x234));
                effects_.add(mem_read32(weapon+0x238));
            }
            if(slot==7 && type==0x801FADA8u && held_pistol_readable(weapon,0x230)) {
                const auto pilot=mem_read32(weapon+0x22C);
                effects_.add(pilot);
                if(!gas_.pilot)gas_.pilot=pilot;
            }
            if(slot==8 && type==0x801FC590u && held_pistol_readable(weapon,0x288))
                effects_.raptors[hand]=weapon;
            if(slot==9 && type==0x801FB908u && held_pistol_readable(weapon,0x340)) {
                effects_.sirian_layers[hand*2]=mem_read32(weapon+0x23C);
                effects_.sirian_layers[hand*2+1]=mem_read32(weapon+0x240);
                // Owner charge cards and local arcs. The parallel world arcs
                // use +2EC..+2F8. Beam impact and third-person flash are separate.
                for(unsigned offset:{0x250u,0x2CCu,0x2D0u,0x2D4u,0x2D8u,
                                     0x30Cu,0x310u,0x314u,0x318u,0x320u,0x324u,0x328u,0x32Cu})
                    effects_.add(mem_read32(weapon+offset));
                const auto sphere=mem_read32(weapon+0x288);
                if(held_pistol_readable(sphere,0x14C) && mem_read32(sphere+0xC8)==actor &&
                   mem_read32(sphere+0x148)==0) {
                    effects_.add(mem_read32(sphere+0xCC));
                    effects_.add(mem_read32(sphere+0x134));
                    if(const auto launch=g_weapon_launches.find(sphere); launch!=g_weapon_launches.end())
                        remember_sirian_muzzle(launch->second,mirror_weapon_vector(sphere+0x20));
                }
            }
            if(slot==11 && held_pistol_readable(weapon,0x244)) {
                effects_.add(mem_read32(weapon+0x240)); // Lighter flame.
                const auto fuse=mem_read32(weapon+0x238);
                if(held_pistol_readable(fuse,0x24) && mem_read32(fuse+0x1C)==0x802171B0u)
                    effects_.add(mem_read32(fuse+0x20));
            }
        }
        collect_launch_proxies();
    }

    ~FirstPersonWeaponProxiesScope() {
        g_first_person_weapon_effects=previous_;
        g_mirrored_gas_view=previous_gas_;
    }

private:
    void collect_launch_proxies() {
        const auto now=game_time();
        for(auto it=g_weapon_launches.begin();it!=g_weapon_launches.end();) {
            const auto [object,launch]=*it;
            if(launch.owner!=effects_.actor) {
                ++it;
                continue;
            }
            const auto& layout=*launch.layout;
            if(!held_pistol_readable(object,0xCC) || mem_read32(object+0x48)!=layout.type ||
               mem_read32(object+0xC8)!=launch.owner) {
                it=g_weapon_launches.erase(it);
                continue;
            }
            if(layout.type==kSirianSphere) {
                if(!held_pistol_readable(object,0x14C)) {
                    it=g_weapon_launches.erase(it);
                    continue;
                }
                const auto phase=mem_read32(object+0x148);
                if(phase==0) {
                    const auto proxy=mem_read32(object+0xCC);
                    const auto owner_mask=mem_read32(launch.owner+0x16C);
                    const bool local_charge=replica_simulation() && owner_mask &&
                        (owner_mask&(owner_mask-1))==0 && weapon_effect_matrix_proxy(proxy) &&
                        mem_read32(proxy+0x30)==owner_mask;
                    if(local_charge || replica_owns_sirian_charge_effect(proxy,launch.owner)) {
                        effects_.add(proxy);
                        effects_.add(mem_read32(object+0x134));
                        remember_sirian_muzzle(it->second,mirror_weapon_vector(object+0x20));
                    }
                }
                // Both layers start at the held sphere, then follow the
                // flight in world space with the same fixed muzzle offset.
                // The impact phase renders at the physical contact point.
                if(phase==1) {
                    if(!it->second.muzzle_shift)remember_sirian_muzzle(it->second,launch.start);
                    const auto shift=it->second.muzzle_shift.value_or(MirrorWeaponVector{});
                    for(const auto offset:{0xCCu,0x134u}) {
                        const auto proxy=mem_read32(object+offset);
                        if(weapon_effect_matrix_proxy(proxy))
                            effects_.launch_proxies.push_back({proxy,launch.start,1.f,shift});
                    }
                }
                ++it;
                continue;
            }

            const auto delta=mirror_weapon_difference(mirror_weapon_vector(object+0x20),launch.start);
            const auto distance_squared=mirror_weapon_dot(delta,delta);
            const auto age=float(now-launch.launch_time);
            // Also expire charges that stick to a wall close to the muzzle.
            if(!(distance_squared>=0.f && distance_squared<kLaunchFadeEnd*kLaunchFadeEnd) ||
               !(age>=0.f && age<.30f)) {
                it=g_weapon_launches.erase(it);
                continue;
            }
            const auto weight=MirroredGasMuzzleView::fade(std::sqrt(distance_squared),1.f,kLaunchFadeEnd)*
                              MirroredGasMuzzleView::fade(age,.09f,.30f);
            if(layout.body_offset && held_pistol_readable(object+layout.body_offset,4))
                add_launch_proxy(mem_read32(object+layout.body_offset),launch.start,weight);
            if(layout.trail_offset && held_pistol_readable(object+layout.trail_offset,4)) {
                const auto trail=mem_read32(object+layout.trail_offset);
                if(held_pistol_readable(trail,4))
                    add_launch_proxy(mem_read32(trail),launch.start,weight);
            }
            ++it;
        }
    }

    void add_launch_proxy(uint32_t proxy,const MirrorWeaponVector& start,float weight) {
        if(weapon_effect_matrix_proxy(proxy))effects_.launch_proxies.push_back({proxy,start,weight,{}});
    }

    const FirstPersonWeaponEffects* previous_;
    MirroredGasMuzzleView* previous_gas_;
    FirstPersonWeaponEffects effects_{};
    MirroredGasMuzzleView gas_{};
};

class FirstPersonWeaponDrawScope {
public:
    explicit FirstPersonWeaponDrawScope(const PPCContext& ctx)
        : mirror_(g_mirror_world_pass && !attached(ctx.r[3])) {}

private:
    static bool attached(uint32_t proxy) {
        const auto* effects=g_first_person_weapon_effects;
        if(!proxy)return false;
        if(effects && effects->attached(proxy))return true;
        if(!replica_simulation() || netplay_render_gui_camera() || netplay_render_discard())return false;
        const auto local=unsigned(g_netplay_local_player.load());
        return local<native_party_capacity() &&
               replica_owns_sirian_charge_effect(proxy,mem_read32(native_party_registry()+local*4));
    }

    MirrorWorldScope mirror_;
};

class MirroredWeaponBeamDrawScope {
public:
    explicit MirroredWeaponBeamDrawScope(uint32_t proxy) {
        const auto* effects=g_first_person_weapon_effects;
        const bool mirror=g_mirror_world_pass;
        const bool comfort=g_wide_angle_view.strength>0.f && g_wide_angle_view.tan_half_x>0.f;
        if((!mirror && !comfort) || !effects || !held_pistol_readable(proxy,0x34))return;
        const bool attachment=comfort && effects->attached(proxy);
        const bool sirian=std::find(effects->sirian_layers.begin(),effects->sirian_layers.end(),proxy)
                          !=effects->sirian_layers.end();
        uint32_t raptor=0;
        for(const auto weapon:effects->raptors)
            if(weapon)
                for(unsigned i=0;i<8;++i)
                    if(mem_read32(weapon+0x24C+i*4)==proxy)raptor=weapon;
        const auto launch=std::find_if(effects->launch_proxies.begin(),effects->launch_proxies.end(),
                                       [proxy](const auto& entry){return entry.proxy==proxy;});
        const bool at_launch=launch!=effects->launch_proxies.end();
        const auto tracer=!at_launch && !sirian && !raptor
            ?native_owner_tracer_target(proxy,effects->actor):std::nullopt;
        if(!attachment && !sirian && !raptor && !tracer && !at_launch)return;
        const auto matrix=mem_read32(proxy+4);
        if(!held_pistol_readable(matrix,0x30))return;

        if(at_launch && launch->muzzle_shift) {
            if(mirror) {
                matrix_=matrix;
                for(unsigned i=0;i<saved_.size();++i)saved_[i]=mem_read32(matrix+4*i);
                for(unsigned row=0;row<3;++row) {
                    const auto address=matrix+16*row+12;
                    mem_write32(address,f2u(u2f(mem_read32(address))+(*launch->muzzle_shift)[row]));
                }
            }
            return;
        }

        constexpr auto camera=0x802921B4u;
        const auto right=mirror_weapon_vector(camera,16);
        const auto eye=mirror_weapon_vector(camera+12,16);
        const auto forward=mirror_weapon_vector(camera+8,16);
        const auto origin=mirror_weapon_vector(matrix+12,16);
        auto muzzle=origin;
        if(raptor)muzzle=mirror_weapon_vector(raptor+0x270);
        if(at_launch)muzzle=launch->start;
        const auto relative=mirror_weapon_difference(muzzle,eye);
        const auto depth=mirror_weapon_dot(relative,forward);
        const auto side=mirror_weapon_dot(relative,right);
        if(!(depth>.08f && depth<6.f && std::abs(side)<2.f))return;

        const float shift=mirror && !attachment?-2.f*side:0.f;
        float weight=at_launch?launch->weight:1.f;
        if(raptor) {
            // RAPTOR's eight individually posed trail sprites have no shared
            // beam matrix. Keep distant sprites in the world and move the
            // centres of the few near the original firing point.
            const auto direction=mirror_weapon_vector(raptor+0x27C);
            const auto distance=mirror_weapon_dot(mirror_weapon_difference(origin,muzzle),direction);
            if(!std::isfinite(distance))return;
            weight=MirroredGasMuzzleView::fade(distance,0.f,6.f);
        }
        const auto displacement=wide_angle_muzzle_displacement(muzzle,mirror);
        if(!comfort && !(std::abs(shift*weight)>.0001f))return;

        MirrorWeaponVector slope{};
        if(sirian)slope[2]=-1.f;
        if(tracer) {
            const auto delta=mirror_weapon_difference(*tracer,origin);
            const auto length2=mirror_weapon_dot(delta,delta);
            if(!(length2>.01f && std::isfinite(length2)))return;
            // Native tracers store their endpoints in geometry, with a
            // translation-only matrix. Hold the world endpoint fixed when
            // compensating for the first-person end.
            for(unsigned col=0;col<3;++col)
                slope[col]=-mirror_weapon_dot(mirror_weapon_vector(matrix+4*col,16),delta)/length2;
        }

        matrix_=matrix;
        for(unsigned i=0;i<saved_.size();++i)saved_[i]=mem_read32(matrix+4*i);
        for(unsigned row=0;row<3;++row) {
            const float adjustment=weight*(right[row]*shift+displacement[row]);
            mem_write32(matrix+16*row+12,f2u(origin[row]+adjustment));
            // Sirian model Z=0..1. Subtract the displacement at Z=1.
            for(unsigned col=0;col<3;++col)
                if(slope[col]!=0.f)
                    mem_write32(matrix+16*row+4*col,
                                f2u(u2f(saved_[row*4+col])+adjustment*slope[col]));
        }
    }

    ~MirroredWeaponBeamDrawScope() {
        if(!matrix_)return;
        for(unsigned i=0;i<saved_.size();++i)mem_write32(matrix_+4*i,saved_[i]);
    }

    MirroredWeaponBeamDrawScope(const MirroredWeaponBeamDrawScope&)=delete;
    MirroredWeaponBeamDrawScope& operator=(const MirroredWeaponBeamDrawScope&)=delete;

private:
    uint32_t matrix_=0;
    std::array<uint32_t,12> saved_{};
};
