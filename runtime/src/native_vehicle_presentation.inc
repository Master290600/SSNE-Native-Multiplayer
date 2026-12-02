// The guest draws first, then advances the world. At render n the latest
// physical pose belongs to the clock sample from render n-1. Display the
// original one-sixtieth delay consistently between completed native poses.
using VehicleDrawClock = std::chrono::steady_clock;
struct VehicleDrawSpan {
    uint32_t address = 0;
    unsigned count = 0;
    bool operator==(const VehicleDrawSpan&) const = default;
};
struct VehicleDrawBinding {
    uint32_t actor = 0, car = 0, mode = 0;
    std::array<VehicleDrawSpan,10> spans{};
    unsigned used = 0, words = 0;
    bool operator==(const VehicleDrawBinding&) const = default;
    bool add(uint32_t address,unsigned count) {
        if (!address || used >= spans.size() || address < 0x80000000u ||
            address > guest_ram_end() - count*4 || address%4) return false;
        spans[used++] = {address,count};
        words += count;
        return true;
    }
};
bool vehicle_draw_readable(uint32_t p,unsigned size) {
    return p >= 0x80000000u && !(p%4) && p <= guest_ram_end()-size;
}
bool vehicle_draw_binding(uint32_t actor,VehicleDrawBinding& b) {
    if (!vehicle_draw_readable(actor,0x790) || mem_read32(actor+0x48)!=game_address(0x80212268u) ||
        mem_read32(actor+0x340)!=3) return false;
    const float health=u2f(mem_read32(actor+0xCC));
    if (!(health>0) || !std::isfinite(health)) return false;
    const auto car=mem_read32(actor+0x6C4), camera=mem_read32(actor+0x368);
    if (!vehicle_draw_readable(car,0x340) || mem_read32(car+0x160)!=actor ||
        !vehicle_draw_readable(camera,0xB0) || mem_read32(camera+4)!=actor) return false;
    const bool pal=mem_read32(0x80000000u)==0x47334250u;
    const uint32_t region_offset=pal?0:0x80u;
    const auto type=mem_read32(car+0x48)-region_offset;
    if ((type!=0x80225568u && type!=0x80224320u && type!=0x80224D30u) ||
        mem_read32(camera)!=0x80210880u+region_offset) return false;
    b.actor=actor; b.car=car; b.mode=mem_read32(camera+0xAC);
    if (!b.add(car+0x20,6) || !b.add(car+0x164,24) || !b.add(camera+0x24,24)) return false;
    constexpr std::array<unsigned,6> wheeled_roots{0xCC,0x214,0x218,0x21C,0x220,0x33C};
    const bool submarine=type==0x80224D30u;
    const unsigned count=submarine?2u:type==0x80224320u?1u:6u;
    for (unsigned i=0;i<count;++i) {
        const auto proxy=mem_read32(car+(submarine?0xCCu+4*i:wheeled_roots[i]));
        if (!vehicle_draw_readable(proxy,0x38) || mem_read32(proxy)!=0x8021E7F8u+region_offset ||
            !b.add(mem_read32(proxy+4),12)) return false;
        if (i==(submarine?1u:0u)) {
            const auto model=mem_read32(proxy+0x20);
            if (!vehicle_draw_readable(model,0xB0) || mem_read32(model)!=0x8021D668u+region_offset) return false;
            const auto bones=mem_read32(model+0x7C);
            if (!bones || bones>128 || !b.add(mem_read32(model+0x78),12*bones)) return false;
        }
    }
    return true;
}
struct VehicleDrawSample {
    VehicleDrawClock::time_point time{};
    std::vector<uint32_t> words;
};
struct VehicleDrawTrack {
    VehicleDrawBinding binding{};
    std::array<VehicleDrawSample,32> history;
    std::vector<uint32_t> visual;
    unsigned next=0, count=0;
    bool restore=false;
    void reset() { binding={}; next=count=0; restore=false; }
    VehicleDrawSample& back(unsigned age) {
        return history[(next+history.size()-1-age)%history.size()];
    }
};
std::array<VehicleDrawTrack,8> vehicle_draw_tracks;
VehicleDrawClock::time_point vehicle_draw_previous{};
uint32_t vehicle_draw_stamp(VehicleDrawClock::time_point time) {
    return uint32_t(std::chrono::duration_cast<std::chrono::microseconds>(time.time_since_epoch()).count());
}
void vehicle_mark_replica_draw(bool gameplay) {
    if (!replica_simulation()) return;
    const int limit=frame_limit();
    const bool driving=gameplay && (limit==0 || limit>60) && player_in_vehicle();
    gpu_note_vehicle_draw(driving?vehicle_draw_stamp(VehicleDrawClock::now()):0);
}

bool vehicle_draw_sample(VehicleDrawTrack& track,const VehicleDrawBinding& binding,
                         VehicleDrawClock::time_point time,VehicleDrawClock::time_point target) {
    if (binding!=track.binding) { track.reset(); track.binding=binding; }
    auto& sample=track.history[track.next];
    sample.time=time;
    sample.words.resize(binding.words);
    unsigned offset=0;
    for (unsigned i=0;i<binding.used;++i) {
        const auto [address,count]=binding.spans[i];
        for (unsigned j=0;j<count;++j) {
            const auto word=mem_read32(address+4*j);
            if (!std::isfinite(u2f(word))) { track.reset(); return false; }
            sample.words[offset++]=word;
        }
    }
    if (track.count) {
        const auto& prior=track.back(0);
        const auto elapsed=std::chrono::duration<double>(time-prior.time).count();
        double distance2=0;
        for (unsigned i=0;i<3;++i) {
            const auto dx=u2f(sample.words[i])-u2f(prior.words[i]);
            distance2+=dx*dx;
        }
        const auto limit=std::max(3.0,160.0*elapsed);
        if (elapsed<=0 || elapsed>.1 || distance2>=limit*limit) track.count=0;
    }
    track.next=(track.next+1)%track.history.size();
    if (track.count<track.history.size()) ++track.count;
    if (track.count<2 || target>=time) return false;
    unsigned age=1;
    while (age+1<track.count && track.back(age).time>target) ++age;
    const auto& a=track.back(age);
    const auto& b=track.back(age-1);
    const auto alpha=std::max(0.f,float(double((target-a.time).count())/double((b.time-a.time).count())));
    track.visual.resize(binding.words);
    offset=0;
    for (unsigned i=0;i<binding.used;++i) {
        const auto count=binding.spans[i].count;
        for (unsigned j=0;j<count;++j,++offset) {
            uint32_t result=a.words[offset];
            if (a.words[offset]!=b.words[offset]) {
                const float left=u2f(a.words[offset]);
                float delta=u2f(b.words[offset])-left;
                if (i==0 && j>=3) delta=std::remainder(delta,6.283185307f);
                result=f2u(left+alpha*delta);
            }
            track.visual[offset]=result;
            track.restore|=result!=sample.words[offset];
        }
    }
    return track.restore;
}
void vehicle_draw_write(VehicleDrawTrack& track,bool restore) {
    if (!track.restore) return;
    const auto& original=track.back(0).words;
    unsigned offset=0;
    for (unsigned i=0;i<track.binding.used;++i) {
        const auto [address,count]=track.binding.spans[i];
        for (unsigned j=0;j<count;++j,++offset)
            if (original[offset]!=track.visual[offset])
                mem_write32(address+4*j,restore?original[offset]:track.visual[offset]);
    }
    if (restore) track.restore=false;
}
bool vehicle_presentation_begin(PPCContext&,bool enabled) {
    if (!enabled && vehicle_draw_previous==VehicleDrawClock::time_point{}) return false;
    const auto now=VehicleDrawClock::now(), previous=vehicle_draw_previous;
    const bool network=g_netplay_active.load();
    gpu_note_vehicle_draw(enabled && (!network || player_in_vehicle())?vehicle_draw_stamp(now):0);
    vehicle_draw_previous=enabled?now:VehicleDrawClock::time_point{};
    if (!enabled || previous==VehicleDrawClock::time_point{} || now-previous>std::chrono::milliseconds(100)) {
        for (auto& track:vehicle_draw_tracks) track.reset();
        return false;
    }
    const auto target=now-std::chrono::duration_cast<VehicleDrawClock::duration>(std::chrono::duration<double>(1./60));
    const unsigned count=network?std::min(8u,native_party_capacity()):4u;
    const auto observed=now_ms();
    bool changed=false;
    for (unsigned i=0;i<vehicle_draw_tracks.size();++i) {
        auto& track=vehicle_draw_tracks[i];
        const auto actor=i>=count || !g_vehicle_input.active(int(i),observed)?0u:
                         network?mem_read32(native_party_registry()+4*i):g_port_player[i];
        VehicleDrawBinding binding;
        if (!vehicle_draw_binding(actor,binding)) { track.reset(); continue; }
        changed|=vehicle_draw_sample(track,binding,previous,target);
    }
    // All inputs, including any shared model resources, were read from the
    // authoritative world. Only commit once all allocations are complete.
    if (changed) for (auto& track:vehicle_draw_tracks) vehicle_draw_write(track,false);
    return changed;
}
void vehicle_presentation_end() {
    // Caller drains any outstanding GX consumers before restoring world RAM.
    for (auto it=vehicle_draw_tracks.rbegin();it!=vehicle_draw_tracks.rend();++it)
        vehicle_draw_write(*it,true);
}
