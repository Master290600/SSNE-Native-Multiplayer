#include "ssne/native_cutscene.h"
#include "ssne/runtime.h"
#include "ssne/game_addresses.h"
#include "ssne/movie_presentation.h"
#include "ssne/recomp_hooks.h"
#include "ssne/replica_simulation.h"
#include "ssne/native_entity.h"
#include "ssne/native_party.h"
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <vector>
namespace ssne {
namespace {
PPCFunc original=nullptr;
PPCFunc initialize_original=nullptr,update_original=nullptr;
uint32_t presentation_object=0,presentation_engine=0,presentation_view=0,saved_mask=0;
uint32_t host_camera_object=0;
std::array<uint32_t,19> saved_view{};
thread_local bool approved=false;
bool readable(uint32_t p,unsigned n){return p>=0x80000000u && n<=guest_ram_size() && p<=guest_ram_end()-n;}
bool valid(uint32_t object){return readable(object,0x178) && mem_read32(object+0x48)==0x80203078u;}
uint32_t selected_cutscene_object() {
    if(mem_read32(0x80000000u)!=0x47334250u || !(mem_read32(0x802ABAD0u)&0x10u) ||
       mem_read32(game_address(0x802DB0E0u))!=4)return 0;
    const auto engine=mem_read32(0x802ABAA0u);
    if(!readable(engine,0x600))return 0;
    const auto view=native_party_view_engine(engine)+0xDC+(native_party_extended()?24u:4u)*76;
    if(!readable(view,76) || !mem_read32(view+0x30))return 0;
    const auto camera=mem_read32(view);
    if(camera<0x13Cu)return 0;
    const auto object=camera-0x13Cu;
    if(!valid(object) || (object!=presentation_object && !mem_read32(object+0x60)))return 0;
    return object;
}
bool authored_border(uint32_t object,float& border){
    // PAL STARTCUTSCENE (80078478-80078538) applies the authored flag and
    // CutSceneBorderSize to the shared camera's upper/lower view coordinates.
    // These settings are loaded locally even when replica mission events are
    // gated, so the replica can use the original layout without running them.
    const auto config=mem_read32(object+0x54);
    if(!readable(config,0x14))return false;
    border=0.f;if(!mem_read32(config+0x10))return true;
    const auto setting=mem_read32(object+0x134);
    if(!readable(setting,0x28))return false;
    border=u2f(mem_read32(setting+0x24));
    return std::isfinite(border) && border>=0.f && border<=1024.f;
}
void initialize_gate(PPCContext& ctx){
    if(replica_simulation())return;const auto object=ctx.r[3];ssne_call_original(ctx,0x80078184,initialize_original);
    if(valid(object) && mem_read32(object+0x60)){
        host_camera_object=object;
        // Original cinematic mask bit4 conflicts with extended player5 models.
        // The cinematic camera shows world models without first-person weapons.
        const auto engine=mem_read32(0x802ABAA0),slot=native_party_extended()?24u:4u;
        const auto view=native_party_view_engine(engine)+0xDC+slot*76;
        if(readable(view,76))mem_write32(view+0x1C,0x80000000u);
    }
}
void update_gate(PPCContext& ctx){if(replica_simulation())return;ssne_call_original(ctx,0x80077D28,update_original);}
void event_gate(PPCContext& ctx) {
    const auto object=ctx.r[3],event=ctx.r[4];
    if(valid(object) && readable(event,4) && mem_read32(event)==5 && !approved) {
        log_message("[coop-native-cutscene-skip-gated] level_ref="+std::to_string(mem_read32(object+0x50)));return;
    }
    ssne_call_original(ctx,0x80077F74,original);
}
}
void install_native_cutscene_gate(){
    if(original || mem_read32(0x80000000u)!=0x47334250u)return;
    const auto* f=ssne_find_func(0x80077F74);if(!f || mem_read32(f->address)!=0x9421FFE0u)return;
    original=f->func;ssne_install_hook(f->address,event_gate);
    const auto* init=ssne_find_func(0x80078184);const auto* update=ssne_find_func(0x80077D28);
    if(!init || !update || mem_read32(init->address)!=0x9421FF78u || mem_read32(update->address)!=0x9421FFB8u)fatal("Unsupported native scripted cutscene camera.");
    initialize_original=init->func;update_original=update->func;
    ssne_install_hook(init->address,initialize_gate);ssne_install_hook(update->address,update_gate);
    observe_native_entities([](const NativeEntityNotice& notice){
        if(notice.event==NativeEntityNotice::Event::LevelExit){presentation_object=presentation_engine=presentation_view=host_camera_object=0;}
        else if(notice.event==NativeEntityNotice::Event::Removing){if(notice.object==presentation_object)clear_native_cutscene_presentation();if(notice.object==host_camera_object)host_camera_object=0;}
    });
}
bool native_cutscene_is_presenting(uint32_t object){
    // A camera entity can keep updating while gameplay still renders player
    // views. Use the viewport selected by the game, including offline play
    // where the multiplayer skip and camera lifetime hooks are inactive.
    return object && selected_cutscene_object()==object;
}
bool native_cutscene_presenting(){return presentation_object!=0 || selected_cutscene_object()!=0;}
void trace_native_cutscene_frame() {
    static const bool enabled=std::getenv("SSNE_TEST_HIDDEN") && std::getenv("SSNE_TEST_CUTSCENE_FRAME_TRACE");
    if(!enabled || native_movie_presenting())return;
    const auto object=selected_cutscene_object();
    if(!object)return;
    uint64_t pose=14695981039346656037ull;
    for(unsigned i=0;i<14;++i){
        pose^=mem_read32(object+0x140u+i*4);
        pose*=1099511628211ull;
    }
    const auto now=std::chrono::steady_clock::now().time_since_epoch();
    const auto us=std::chrono::duration_cast<std::chrono::microseconds>(now).count();
    const auto reference=mem_read32(object+0x50u);
    log_message("[native-cutscene-frame] us="+std::to_string(us)+" ref="+std::to_string(reference)+
                " pose="+std::to_string(pose));
}
bool validate_native_cutscene_checkpoint(const NativeCutsceneCheckpoint& s,std::string& error){
    if(replica_simulation() || approved || presentation_object){error="Cutscene checkpoint requires idle host context";return false;}
    if(s.active>1 || (s.camera ? (!valid(s.camera) || mem_read32(s.camera+0x50)!=s.reference || bool(mem_read32(s.camera+0x60))!=bool(s.active)) : (s.reference || s.active))){error="Saved cinematic camera does not match restored RAM";return false;}
    return true;
}
bool capture_native_cutscene_checkpoint(NativeCutsceneCheckpoint& s,std::string& error){
    s={host_camera_object,host_camera_object?mem_read32(host_camera_object+0x50):0,host_camera_object?uint32_t(mem_read32(host_camera_object+0x60)!=0):0};
    return validate_native_cutscene_checkpoint(s,error);
}
void restore_native_cutscene_checkpoint(const NativeCutsceneCheckpoint& s){host_camera_object=s.camera;}
unsigned native_cutscene_camera_differences(const std::array<float,14>& camera){
    if(!valid(presentation_object) || !readable(presentation_view,76))return 16;
    unsigned differences=0;for(unsigned i=0;i<14;++i)differences+=mem_read32(presentation_object+0x140+i*4)!=f2u(camera[i]);
    differences+=mem_read32(presentation_view)!=presentation_object+0x13C;
    float border=0.f;
    if(!authored_border(presentation_object,border))++differences;
    differences+=mem_read32(presentation_view+4)!=0;
    differences+=mem_read32(presentation_view+8)!=f2u(border);
    differences+=mem_read32(presentation_view+0xC)!=0;
    differences+=mem_read32(presentation_view+0x10)!=f2u(border>0.f?-border:0.f);
    differences+=mem_read32(presentation_view+0x14)!=0;
    differences+=mem_read32(presentation_view+0x18)!=3;
    differences+=mem_read32(presentation_view+0x30)!=1;return differences;
}
void clear_native_cutscene_presentation(){
    if(presentation_object && readable(presentation_view,76) && mem_read32(0x802ABAA0)==presentation_engine){
        for(unsigned i=0;i<saved_view.size();++i)mem_write32(presentation_view+i*4,saved_view[i]);
        mem_write32(0x802ABAD0,saved_mask);
        log_message("[coop-client-cutscene-camera-cleared]");
    }
    presentation_object=presentation_engine=presentation_view=0;
}
bool present_native_cutscene(PPCContext& context,uint32_t object,const std::array<float,14>& camera,std::string& error){
    if(!replica_simulation() || !valid(object) || mem_read32(object+0x13C)!=0x80203320u){error="Replica native camera entity unavailable";return false;}
    for(auto value:camera)if(!std::isfinite(value) || std::abs(value)>1000000.f){error="Invalid replica camera values";return false;}
    if(camera[12]<=0 || camera[12]>=180 || camera[13]<0 || camera[13]>1024){error="Invalid replica camera projection";return false;}
    float border=0.f;if(!authored_border(object,border)){error="Replica native cinematic border settings unavailable";return false;}
    const auto engine=mem_read32(0x802ABAA0),slot=native_party_extended()?24u:4u;
    if(!readable(engine,0x600)){error="Replica native camera engine unavailable";return false;}
    const auto view=native_party_view_engine(engine)+0xDC+slot*76;
    if(!readable(view,76)){error="Replica native shared view unavailable";return false;}
    if(presentation_object!=object || presentation_engine!=engine){
        clear_native_cutscene_presentation();presentation_object=object;presentation_engine=engine;presentation_view=view;
        saved_mask=mem_read32(0x802ABAD0);for(unsigned i=0;i<saved_view.size();++i)saved_view[i]=mem_read32(view+i*4);
        log_message("[coop-client-cutscene-camera-bound] level_ref="+std::to_string(mem_read32(object+0x50))+" view="+std::to_string(slot)+" border="+std::to_string(border));
    }
    for(unsigned i=0;i<camera.size();++i)mem_write32(object+0x140+i*4,f2u(camera[i]));
    // Preserve the same native letterboxed rectangle as STARTCUTSCENE. A
    // full-screen replica rectangle loses the host's top and bottom borders.
    mem_write32(view,object+0x13C);mem_write32(view+4,0);mem_write32(view+8,f2u(border));
    mem_write32(view+0xC,0);mem_write32(view+0x10,f2u(border>0.f?-border:0.f));
    mem_write32(view+0x14,0);mem_write32(view+0x18,3);mem_write32(view+0x1C,0x80000000u);mem_write32(view+0x30,1);
    mem_write32(0x802ABAD0,0x10);return true;
}
bool request_native_cutscene_skip(PPCContext& context,uint32_t object,std::string& error){
    if(!original || replica_simulation() || !valid(object) || !mem_read32(object+0x60) || context.r[13]!=0x802E22A0 || !readable(context.r[1]-0x300,0x300)){
        error="Authoritative native cutscene skip unavailable";return false;
    }
    std::vector<uint8_t> stack(0x300);for(unsigned i=0;i<stack.size();++i)stack[i]=mem_read8(context.r[1]-0x300+i);
    PPCContext call=context;call.msr&=~0x8000u;call.r[1]-=0x100;mem_write32(call.r[1],context.r[1]);
    const auto message=context.r[1]-0x60;for(unsigned i=0;i<0x40;i+=4)mem_write32(message+i,0);
    mem_write32(message,5);call.r[3]=object;call.r[4]=message;
    struct Approval{bool previous=approved;Approval(){approved=true;}~Approval(){approved=previous;}} approval;
    try{ssne_call(call,0x80077F74);}catch(...){for(unsigned i=0;i<stack.size();++i)mem_write8(context.r[1]-0x300+i,stack[i]);throw;}
    for(unsigned i=0;i<stack.size();++i)mem_write8(context.r[1]-0x300+i,stack[i]);
    log_message("[coop-native-cutscene-skip-approved] level_ref="+std::to_string(mem_read32(object+0x50)));return true;
}
}
