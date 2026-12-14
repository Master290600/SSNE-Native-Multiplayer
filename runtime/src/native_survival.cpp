#include "ssne/native_survival.h"
#include "ssne/survival_roster.h"
#include "ssne/native_party.h"
#include "ssne/recomp_hooks.h"
#include "ssne/runtime.h"
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>
#include <limits>
#include <set>
#include <utility>
namespace ssne {namespace {
constexpr uint32_t preload_address=0x8009786Cu,resource_flags=0x80277A34u;
using survival::roster;
std::atomic<bool> enabled{false},prepared{false};std::atomic<uint64_t> resource_revision{0};
bool project_resources=false;
bool installed=false;PPCFunc preload_previous=nullptr,level_release_previous=nullptr,shutdown_previous=nullptr;std::string resource_error;
thread_local bool preparing=false;
bool range(uint32_t p,uint64_t n){return p>=0x80000000u && n<=guest_ram_size() && uint64_t(p)+n<=guest_ram_end();}
bool point_valid(const NativeSurvivalPoint& point){return std::all_of(point.begin(),point.end(),[](float v){return std::isfinite(v) && std::abs(v)<=1000000.f;});}
bool pal(){return mem_read32(0x80000000u)==0x47334250u;}
bool fingerprint(uint32_t a,uint32_t n,uint64_t wanted){if(!range(a,n))return false;uint64_t h=14695981039346656037ull;for(uint32_t i=0;i<n;++i){h^=mem_read8(a+i);h*=1099511628211ull;}return h==wanted;}

// The original 8009786C path prepares voices in StreamData.dat. Enemy models
// live in an embedded SSG group inside the user's campaign SSW, not loose SSM
// files. Import the group through the original resource APIs; never construct
// the campaign level or run its actors, scripts, player starts or progress.
struct TextureLease {uint32_t node=0,instance=0;};
struct ModelPack {uint32_t owner=0,bytes=0,group=0,bank=0,engine=0,level=0;std::vector<TextureLease> textures;} models,opening_models;
// Rlevel2_3 has the opening Dum Dum, its flying counterpart and the
// Roman enemies with their auxiliary actors. Accept stock and patched PAL.
constexpr uint32_t opening_stock_bytes=11994688u,opening_bytes=11995981u;
constexpr uint32_t stock_resource_bytes=11995808u;
// The launcher adds its campaign grenade pickups to this same PAL map.
// The contained model and texture banks retain the original layout.
constexpr uint32_t grenade_resource_bytes=11999045u;
struct ResourceStack {
    uint32_t start;std::array<uint8_t,0x4000> bytes;
    explicit ResourceStack(uint32_t sp):start(sp-0x4000u){std::memcpy(bytes.data(),host_ptr(start),bytes.size());}
    ~ResourceStack(){std::memcpy(host_ptr(start),bytes.data(),bytes.size());}
};
bool resource_context(const PPCContext& c){return pal() && c.r[13]==0x802E22A0u && c.r[1]>=0x80004000u && range(c.r[1]-0x4000,0x4000);}
// Blocking original DVD/import work needs its entry interrupt state. The
// runtime dispatches IRQs on its separate IRQ CPU/stack and resumes this private
// call on the same host stack; preserving EE does not leak caller registers.
PPCContext resource_call(const PPCContext& c){auto call=c;call.r[1]-=0x400;mem_write32(call.r[1],c.r[1]);return call;}
bool engine_valid(uint32_t engine){return range(engine,0xD4) && mem_read32(engine)==0x8021C600u;}
bool bank_registered(uint32_t engine,uint32_t bank){if(!engine_valid(engine))return false;for(unsigned i=0;i<10;++i)if(mem_read32(engine+0x8C+i*4)==bank)return true;return false;}
bool pack_range(const ModelPack& pack,uint32_t p,uint32_t n){
    return p>=pack.owner && uint64_t(p)+n<=uint64_t(pack.owner)+pack.bytes && range(p,n);
}
uint32_t resource_pack_size(uint32_t owner,bool opening){
    if(owner<32 || !range(owner-32,0x40))return 0;
    const auto block=mem_read32(owner-0x18);
    for(const auto size:{stock_resource_bytes,grenade_resource_bytes})
        if(!opening && block>=size+32 && block<=size+128 && range(owner-32,size+32))return size;
    for(const auto size:{opening_stock_bytes,opening_bytes})
        if(opening && block>=size+32 && block<=size+128 && range(owner-32,size+32))return size;
    return 0;
}
bool bank_valid(const ModelPack& p){return p.owner && range(p.owner,p.bytes) && pack_range(p,p.group,0x20) && range(p.bank,0x18) && mem_read32(p.bank)==0x8021DA98u && mem_read32(p.bank+4)==p.group && mem_read32(p.bank+8)==p.engine && mem_read32(p.bank+0xC)==p.engine+4 && mem_read32(p.bank+0x10)==1 && bank_registered(p.engine,p.bank);}
bool native_model(uint32_t model){return range(model,0x34) && mem_read32(model)==0x8021DC50u && range(mem_read32(model+0xC),0x50);}
bool models_valid(uint32_t level){if(!range(level,0x298))return false;for(const auto& e:roster)if(!native_model(mem_read32(level+4+e.definition*4)))return false;return true;}
bool resource_heap(uint32_t sda,uint32_t bytes,std::string& error){
    const auto handle=int32_t(mem_read32(sda-0x6DE0));const auto count=mem_read32(sda-0x5CB8),table=mem_read32(sda-0x5CBC);
    if(handle<0 || count>64 || unsigned(handle)>=count || !range(table,uint64_t(count)*24)){error="Survival native resource heap is unavailable";return false;}
    const auto entry=table+unsigned(handle)*24,total=mem_read32(entry);uint64_t available=0;uint32_t largest=0,second_largest=0;std::set<uint32_t> visited;
    for(auto block=mem_read32(entry+4);block;block=mem_read32(block+4)){
        if(!range(block,32) || block%32 || !visited.insert(block).second || visited.size()>4096){error="Survival resource heap free list is invalid";return false;}
        const auto size=mem_read32(block+8);if(size<32 || size%32 || !range(block,size) || size>total){error="Survival resource heap block is invalid";return false;}
        if(size>=largest){second_largest=largest;largest=size;}
        else second_largest=std::max(second_largest,size);
        available+=size;if(available>total){error="Survival resource heap accounting is invalid";return false;}
    }
    // PAL 80116084 uses 32-byte alignment and a 32-byte block header.
    const uint32_t owner_bytes=(bytes+63u)&~31u;
    // Account for the launcher-patched relocation table (0x1AF04 entries)
    // alongside the original 128 KiB streaming buffer and inflate state.
    constexpr uint32_t import_workspace=640u*1024u;
    constexpr uint32_t scene_and_actor_reserve=4u*1024*1024;
    const bool owner_fits=largest>=owner_bytes;
    // Best-fit can leave the workspace in the owner's tail or another block.
    const bool workspace_fits=largest>=owner_bytes+import_workspace ||
                              second_largest>=import_workspace;
    log_message("[survival-native-heap] largest="+std::to_string(largest)+" free="+std::to_string(available));
    if(!owner_fits || !workspace_fits || available<owner_bytes+import_workspace+scene_and_actor_reserve){
        error="Insufficient native heap for the Survival models, import workspace and live players";
        return false;
    }
    return true;
}
bool packed_roster(const ModelPack& pack,bool opening,std::string& error){
    const auto owner=pack.owner,group=pack.group;
    if(!pack.bytes || mem_read32(owner)!=1 || mem_read32(owner+4)!=100 || !pack_range(pack,group,0x20) ||
       mem_read32(group)!=1 || mem_read32(group+4)!=100){error="Survival campaign resource group has an unsupported original format or extent";return false;}
    std::set<std::string> found;std::set<uint32_t> visited;
    for(auto node=mem_read32(group+8);node;node=mem_read32(node)){
        if(!pack_range(pack,node,0x20) || !visited.insert(node).second || visited.size()>512){error="Survival campaign model list is invalid";return false;}
        const auto text=mem_read32(node+4);std::string name;
        for(unsigned i=0;i<96;++i){if(!pack_range(pack,text+i,1)){error="Survival packed model name is unavailable";return false;}const auto ch=mem_read8(text+i);if(!ch)break;if(ch<32 || ch>126 || i==95){error="Survival packed model name is invalid";return false;}name+=char(ch>='A' && ch<='Z'?ch+'a'-'A':ch);}
        if(mem_read32(node+8))continue;
        if(!pack_range(pack,mem_read32(node+0xC),0x50)){error="Survival packed model descriptor is unavailable";return false;}
        found.insert(name);
    }
    const auto bank=opening?survival::Bank::Rome:survival::Bank::China;
    for(const auto& e:roster)if(e.bank==bank && !found.contains(e.model)){
        error=std::string("Survival bank is missing ")+e.model;
        return false;
    }
    if(opening)for(const auto name:{"propeller","antspear","antspearhead","l_wheel","squidpoon"}){
        if(!found.contains(name)){error=std::string("Missing Roman accessory: ")+name;return false;}
    }
    return true;
}
bool native_texture(uint32_t texture){return range(texture,0x64) && mem_read32(texture)==0x8021E1D0u && mem_read32(texture+0x60)>0 && mem_read32(texture+0x60)<1000000;}
bool collect_main_textures(const ModelPack& pack,std::vector<uint32_t>& nodes,std::string& error){
    std::set<uint32_t> visited;
    for(auto node=mem_read32(pack.owner+0xC);node;node=mem_read32(node)){
        if(!pack_range(pack,node,0x20) || !visited.insert(node).second || visited.size()>512){error="Survival original main texture list is invalid";return false;}
        const auto width=mem_read32(node+8),height=mem_read32(node+0xC);
        if(mem_read32(node+4)>4 || !width || !height || width>2048 || height>2048){error="Survival original texture format or dimensions are unsupported";return false;}
        nodes.push_back(node);
    }
    if(nodes.empty()){error="Survival original main texture list is missing";return false;}return true;
}
bool load_bank(PPCContext& c,ModelPack& target,bool opening,std::string& error){
    if(!resource_context(c)){error="Survival original resource context is unavailable";return false;}
    if(!(c.msr&0x8000u)){error="Survival original resource import requires an interrupt-enabled load context";return false;}
    const auto level=mem_read32(0x802DACC0),engine=mem_read32(0x802ABAA0);
    if(!range(level,0x298) || !engine_valid(engine)){error="Survival original level or resource engine is unavailable";return false;}
    if(target.owner){if(target.level==level && bank_valid(target) && models_valid(level))return true;error="Previous Survival model ownership has not finished native cleanup";return false;}
    bool free_slot=false;for(unsigned i=0;i<10;++i)free_slot|=!mem_read32(engine+0x8C+i*4);
    if(!free_slot){error="Native resource engine has no free Survival bank slot";return false;}
    if(!resource_heap(c.r[13],opening?opening_bytes:grenade_resource_bytes,error))return false;
    ResourceStack scratch(c.r[1]);auto call=resource_call(c);const auto path=c.r[1]-0x200;
    const char* donor=opening?"Levels/Rlevel2_3.ssw":project_resources?"EditorSurvivalResources.ssw":"Levels/Clevel5_4.ssw";for(unsigned i=0;i<=std::strlen(donor);++i)mem_write8(path+i,uint8_t(donor[i]));
    log_message("[survival-native-import-context] msr="+std::to_string(call.msr)+" stack="+std::to_string(call.r[1]));
    call.r[3]=path;call.r[4]=1;ssne_call(call,0x80120F9Cu);const auto owner=call.r[3];
    if(!range(owner,0x84)){error="The original campaign resource pack could not be imported";return false;}
    const auto group=mem_read32(owner+0x7C);
    ModelPack pack{owner,resource_pack_size(owner,opening),group,0,engine,level,{}};
    std::vector<uint32_t> texture_nodes;
    if(!packed_roster(pack,opening,error) || !collect_main_textures(pack,texture_nodes,error)){
        call=resource_call(c);call.r[3]=owner;ssne_call(call,0x80120EF0u);return false;
    }
    target=std::move(pack);
    // Exact texture-only work from original PAL80134754. These descriptors are
    // shared by SSW target but live on the outer root+0C list, not SSG+18.
    // Serialized +1C holds a checksum, which must never be treated as an object.
    // No CcWorld, campaign geometry, actors or scripts are constructed here.
    for(const auto node:texture_nodes){
        mem_write32(node+0x1C,0);call=resource_call(c);call.r[3]=node;call.r[4]=engine;ssne_call(call,0x80131C6Cu);
        const auto instance=mem_read32(node+0x1C);
        if(!native_texture(instance)){error="Original Survival texture initialization failed";return false;}
        target.textures.push_back({node,instance});
    }
    log_message("[survival-native-textures] original outer SSW textures initialized="+std::to_string(target.textures.size()));
    call=resource_call(c);call.r[3]=group;call.r[4]=engine+4;call.r[5]=engine;call.r[6]=1;ssne_call(call,0x8012D8A0u);
    target.bank=call.r[3];
    if(!bank_valid(target)){error="Original campaign resource bank could not be registered";return false;}
    const auto bank=opening?survival::Bank::Rome:survival::Bank::China;
    unsigned count=0;
    for(const auto& e:roster){
        if(e.bank!=bank)continue;
        call=resource_call(c);call.r[3]=level;call.r[4]=e.definition;
        ssne_call(call,0x8010B9A0u);
        if(!native_model(mem_read32(level+4+e.definition*4))){
            error="Original Survival model load failed for definition "+std::to_string(e.definition);
            return false;
        }
        ++count;
    }
    log_message("[survival-native-models] "+std::string(donor)+" verified="+std::to_string(count));
    return true;
}
bool prepare_models(PPCContext& c,std::string& error){
    if(!load_bank(c,models,false,error) || !load_bank(c,opening_models,true,error))return false;
    // PAL 800E20C4 resolves the effect table before the Survival banks exist.
    // Retry just the absent harpy slot through the same engine lookup. This
    // acquires its own reference, released normally by PAL 800E2178.
    constexpr uint32_t index=23, slot=0x802D9A68u+index*4, name=0x802165E0u+index*4;
    constexpr char expected[]="harpyprojectile01_RB";
    const auto engine=mem_read32(0x802ABAA0u), label=mem_read32(name);
    if(!mem_read32(slot) && resource_context(c) && engine_valid(engine) &&
       mem_read32(0x8021C640u)==0 && mem_read32(0x8021C644u)==0x80119844u &&
       ssne_find_func(0x80119844u) && range(label,sizeof(expected)) &&
       !std::memcmp(host_ptr(label),expected,sizeof(expected))){
        ResourceStack scratch(c.r[1]);
        auto call=resource_call(c);
        call.r[3]=engine;call.r[4]=slot;call.r[5]=label;
        ssne_call(call,0x80119844u);
        if(call.r[3])mem_write32(slot,0);
        log_message(mem_read32(slot)?"[survival-texture] harpy projectile resolved from campaign bank":
                                     "[survival-texture] harpy projectile unavailable after bank load");
    }
    return true;
}
void release_bank(PPCContext& c,ModelPack& target){
    if(!target.owner)return;prepared=false;
    if(!resource_context(c) || (target.bank && (!bank_valid(target) || mem_read32(target.bank+0x14)!=1))){log_message("[survival-native-models] retained pack until original model references are released");return;}
    // Texture/effect holders retain texture instances independently of the
    // bank. Require only our initial references before freeing any backing.
    for(const auto& texture:target.textures)if(!pack_range(target,texture.node,0x20) || mem_read32(texture.node+0x1C)!=texture.instance || !native_texture(texture.instance) || mem_read32(texture.instance+0x60)!=1){log_message("[survival-native-models] retained pack until original texture references are released");return;}
    ResourceStack scratch(c.r[1]);auto call=resource_call(c);
    if(target.bank){call.r[3]=target.bank;ssne_call(call,0x8012D6A8u);
        if(bank_registered(target.engine,target.bank)){log_message("[survival-native-models] original bank cleanup is pending; source pack retained");return;}target.bank=0;
    }
    // Exact release counterpart of original PAL801347B0, after all models.
    for(const auto& texture:target.textures){call=resource_call(c);call.r[3]=texture.instance;ssne_call(call,0x8013196Cu);}
    target.textures.clear();call=resource_call(c);call.r[3]=target.owner;ssne_call(call,0x80120EF0u);target={};log_message("[survival-native-models] original bank, main textures and owning import released after native teardown");
}
void release_models(PPCContext& c){
    release_bank(c,opening_models);
    release_bank(c,models);
}
void level_release(PPCContext& c){const auto level=c.r[3];const auto entry=c;ssne_call_original(c,0x8010AC40u,level_release_previous);if(models.owner && models.level==level){auto cleanup=entry;release_models(cleanup);}}
void shutdown(PPCContext& c){const auto entry=c;ssne_call_original(c,0x80166480u,shutdown_previous);if(models.owner){auto cleanup=entry;release_models(cleanup);}}

// A Survival effect may request a single-texture layer without a binding.
// The PAL binder would read the disc ID at address zero as a texture pointer,
// enqueue an invalid ARAM transfer and spin in 8010E678. Use the engine's
// untextured layer for this draw only. Never reuse the previous GX texture.
constexpr uint32_t material_layer=0x80123D0Cu;
PPCFunc layer_previous=nullptr;
void setup_survival_layer(PPCContext& c){
    if(c.r[4]==1 && enabled.load(std::memory_order_acquire) && c.r[13]==0x802E22A0u){
        const auto layer=range(c.r[3],16)?mem_read32(c.r[3]+12):0;
        const auto tex=range(layer,0x14)?mem_read32(layer):0;
        bool usable=range(tex,0x64);
        if(usable){
            const auto descriptor=mem_read32(tex+12);
            if(descriptor){
                const auto src=range(descriptor,8)?mem_read32(descriptor):0;
                const auto bytes=range(descriptor,8)?mem_read32(descriptor+4):0;
                const auto dst=mem_read32(c.r[13]-0x5CA8u);
                usable=bytes && !((src|dst|bytes)&31u) && uint64_t(src)+bytes<=(16u<<20) && range(dst,bytes);
            }
        }
        if(!usable){
            c.r[4]=0;
            static bool reported=false;
            if(!reported){
                reported=true;
                log_message("[survival-material] missing layer, using PAL untextured pass");
            }
        }
    }
    ssne_call_original(c,material_layer,layer_previous);
}
void preload(PPCContext& c){
    const auto entry=c;
    const bool use=enabled.load(std::memory_order_acquire) && !preparing && pal() && c.r[13]==0x802E22A0u && range(resource_flags,60*4);
    struct Guard {bool before;explicit Guard(bool use):before(preparing){if(use)preparing=true;}~Guard(){preparing=before;}} guard(use);
    if(use){prepared=false;for(const auto& e:roster)mem_write32(resource_flags+e.definition*4,1);}
    ssne_call_original(c,preload_address,preload_previous);
    if(use){auto load=entry;std::string error;const bool ready=prepare_models(load,error);resource_error=ready?std::string{}:error;prepared.store(ready,std::memory_order_release);if(ready)resource_revision.fetch_add(1,std::memory_order_release);log_message(ready?"[survival-native-resources] original audio and native enemy models are ready":"[survival-native-resources] Survival unavailable: "+error);}
}
float distance(const NativeSurvivalPoint& a,const NativeSurvivalPoint& b){return std::hypot(std::hypot(a[0]-b[0],a[2]-b[2]),a[1]-b[1]);}
bool anchor(uint32_t node,NativeSurvivalPoint& p){
    if(!range(node,0x88))return false;
    for(unsigned i=0;i<12;++i){const float v=u2f(mem_read32(node+0x54+i*4));if(!std::isfinite(v) || std::abs(v)>1000000.f)return false;}
    for(unsigned i=0;i<3;++i)p[i]=u2f(mem_read32(node+0x60+i*16));return point_valid(p);
}
}
void configure_native_survival_project_resources(){project_resources=true;}
void configure_native_survival(bool value){const bool old=enabled.exchange(value,std::memory_order_acq_rel);if(!value || !old)prepared.store(false,std::memory_order_release);}
bool native_survival_importing_resources(){return preparing;}
bool native_survival_enabled(){return enabled.load(std::memory_order_acquire);}
bool native_survival_available(){return installed && pal();}
bool native_survival_resources_ready(){return native_survival_available() && enabled.load(std::memory_order_acquire) && prepared.load(std::memory_order_acquire) && bank_valid(models) && bank_valid(opening_models) && opening_models.level==models.level && mem_read32(0x802DACC0u)==models.level && models_valid(models.level);}
std::string native_survival_resource_error(){return resource_error.empty() && native_survival_enabled() && !native_survival_resources_ready()?"Survival native model resources are not ready":resource_error;}
uint64_t native_survival_resource_revision(){return resource_revision.load(std::memory_order_acquire);}
void install_native_survival(){
    if(installed || !pal())return;
    const auto* entry=ssne_find_func(preload_address);
    if(!entry || !entry->func || !ssne_find_func(0x8010B514u) ||
       !fingerprint(preload_address,0x168,0x42B94ACA0D798CA6ull) || !fingerprint(0x80097854u,0x18,0xCBF7242F71F3234Full) ||
       !fingerprint(0x80120F9Cu,0x20,0x5A2FA0FF3C29BBEAull) || !fingerprint(0x80120EF0u,0xAC,0x684B3999C9E20338ull) ||
       !fingerprint(0x8012D8A0u,0x94,0x40AEE1C2296DF5D7ull) || !fingerprint(0x8012D544u,0xA4,0x243B53BB742AA162ull) ||
       !fingerprint(0x80118C64u,0x34,0x669BD134A1A8A3A1ull) || !fingerprint(0x80118C98u,0x38,0x7B88BFFF579141CDull) ||
       !fingerprint(0x8012D6A8u,0x58,0x844966D699F810D6ull) || !fingerprint(0x8012D710u,0x5C,0xDD652AF65CE023A2ull) ||
       !fingerprint(0x80134754u,0x5C,0x17222951F92EA9D1ull) || !fingerprint(0x801347B0u,0x60,0xFA1D444EFE6EAFEBull) ||
       !fingerprint(0x80131C6Cu,0x320,0x3106241ECCB5D108ull) || !fingerprint(0x80131740u,0x98,0xDCE75446A90583CAull) ||
       !fingerprint(0x801317D8u,0x190,0x50207F4825434236ull) || !fingerprint(0x8013196Cu,0x84,0x6010086737D6E703ull) ||
       !fingerprint(0x801319F0u,0x58,0xD8A7137AD76C270Full) || !fingerprint(0x8010B9A0u,0x840,0xEB31F1A98D388E23ull) || !fingerprint(0x8010AC40u,0x204,0x25CF3E85A656CC51ull) ||
       !fingerprint(0x80166480u,0x2A4,0x9505A42F32AAF915ull) || !fingerprint(0x8010B0ACu,0x468,0xB8CD23C5139E9F19ull) || !fingerprint(0x8010B514u,0x78,0x8C6682061792AB6Aull)){
        resource_error="Original PAL Survival model-resource revision is unavailable";log_message("[survival-native-resources] "+resource_error);return;
    }
    if(const auto* layer=ssne_find_func(material_layer);layer && layer->func &&
       fingerprint(material_layer,10684,0xDE72322195D12991ull)){
        const auto prev=*ssne_hook_slot(material_layer);
        layer_previous=prev?prev:layer->func;
        ssne_install_hook(material_layer,setup_survival_layer);
    }
    const auto previous=*ssne_hook_slot(preload_address);preload_previous=previous?previous:entry->func;
    const auto level_previous=*ssne_hook_slot(0x8010AC40u),scene_previous=*ssne_hook_slot(0x80166480u);
    const auto* level_entry=ssne_find_func(0x8010AC40u);const auto* scene_entry=ssne_find_func(0x80166480u);
    if(!level_entry || !scene_entry)return;
    level_release_previous=level_previous?level_previous:level_entry->func;shutdown_previous=scene_previous?scene_previous:scene_entry->func;
    ssne_install_hook(preload_address,preload);ssne_install_hook(0x8010AC40u,level_release);ssne_install_hook(0x80166480u,shutdown);installed=true;log_message("[survival-native-resources] guarded original PAL preload installed");
}
bool prepare_native_survival_player_start(PPCContext& c,uint32_t actor,std::string& error){
    error.clear();
    if(!native_survival_enabled() || mem_read32(0x802DB8CCu)!=1)return true;
    if(!native_survival_available() || c.r[13]!=0x802E22A0u || c.r[1]<0x80000800u || !range(c.r[1]-0x800,0x800) || !native_player_collision_radius(actor)){
        error="Survival native cooperative player-start context unavailable";return false;
    }
    const auto level=mem_read32(0x802DACC0u);if(!range(level,0x2DC)){error="Survival player-start level unavailable";return false;}
    auto checked=[&](uint32_t node){NativeSurvivalPoint p;return anchor(node,p) && range(mem_read32(node+0x84),8);};
    const auto primary=mem_read32(level+0x2A8);
    if(primary){if(checked(primary))return true;error="Survival primary-start descriptor is invalid";return false;}
    const auto count=mem_read32(level+0x2D8);if(!count || count>10){error="Survival map has no bounded multiplayer spawn list";return false;}
    uint32_t selected=0;
    NativeSurvivalPoint selected_point{};
    unsigned selected_sites=0;
    const auto player_radius=*native_player_collision_radius(actor);
    constexpr unsigned desired_sites=3;
    for(unsigned i=0;i<count;++i){
        const auto node=mem_read32(level+0x2B0+i*4);NativeSurvivalPoint p;
        if(!checked(node) || !anchor(node,p))continue;
        if(selected_sites==desired_sites && p[1]>=selected_point[1])continue;
        auto above=p,below=p;above[1]+=4.f;below[1]-=8.f;std::optional<NativeSegmentHit> floor;std::string why;
        if(!native_world_segment(c,above,below,floor,why)){error="Survival primary floor query failed: "+why;return false;}
        if(!floor || floor->normal[1]<.725f || std::abs(floor->position[1]-p[1])>2.f)continue;
        auto centre=p;centre[1]=floor->position[1]+player_radius/floor->normal[1]+.05f;auto down=centre;down[1]-=.05f;NativeSphereResult volume;
        if(!native_world_sphere(c,centre,down,player_radius,volume,why)){error="Survival primary clearance query failed: "+why;return false;}
        if(distance(volume.position,centre)>.15f)continue;
        // Some authored DM starts sit in isolated passages or on separate
        // floors. Survival needs a start with room for an approaching wave.
        std::vector<NativeSurvivalPoint> sites;
        for(unsigned probe=0;probe<desired_sites;++probe){
            NativeSurvivalPoint site;
            if(!choose_native_survival_spawn(c,0,{centre},sites,i+probe,site,why))break;
            sites.push_back(site);
        }
        if(!selected || sites.size()>selected_sites || (sites.size()==selected_sites && p[1]<selected_point[1])){
            selected=node;
            selected_point=p;
            selected_sites=unsigned(sites.size());
        }
    }
    if(!selected){error="Survival multiplayer map has no clear grounded authored player start";return false;}
    // 8010B514 is the original borrowed-pointer setter and notification path,
    // not an owning resource constructor. Its anchor remains owned by the map.
    struct Scratch {uint32_t start;std::array<uint8_t,0x800> bytes;explicit Scratch(uint32_t sp):start(sp-0x800){std::memcpy(bytes.data(),host_ptr(start),bytes.size());}~Scratch(){std::memcpy(host_ptr(start),bytes.data(),bytes.size());}} scratch(c.r[1]);
    auto call=c;call.msr&=~0x8000u;call.r[1]-=0x100;mem_write32(call.r[1],c.r[1]);call.r[3]=level;call.r[4]=selected;
    ssne_call(call,0x8010B514u);
    if(mem_read32(level+0x2A8)!=selected){error="Original Survival primary-start setter did not complete";return false;}
    log_message("[survival-native-start] clear authored multiplayer anchor bound through original cooperative start setter x="+std::to_string(selected_point[0])+" y="+std::to_string(selected_point[1])+" z="+std::to_string(selected_point[2])+" enemy_sites="+std::to_string(selected_sites));return true;
}
bool capture_native_survival_anchors(std::vector<NativeSurvivalPoint>& out,std::string& error){
    out.clear();error.clear();
    if(!native_survival_available() || !native_survival_enabled() || mem_read32(0x8010B0ACu)!=0x9421FF20u){error="Native Survival spawn schema unavailable";return false;}
    const auto level=mem_read32(0x802DACC0u);if(!range(level,0x2DC)){error="Native Survival level unavailable";return false;}
    const auto count=mem_read32(level+0x2D8);if(count>10){error="Native multiplayer spawn count is invalid";return false;}
    for(unsigned i=0;i<count;++i){NativeSurvivalPoint p;if(!anchor(mem_read32(level+0x2B0+i*4),p)){error="Native multiplayer spawn matrix is invalid";out.clear();return false;}if(std::none_of(out.begin(),out.end(),[&](const auto& q){return distance(p,q)<.1f;}))out.push_back(p);}
    if(out.empty()){NativeSurvivalPoint p;if(anchor(mem_read32(level+0x2A8),p))out.push_back(p);}
    if(out.empty()){error="This map has no supported native spawn anchors";return false;}return true;
}
float native_survival_spawn_radius(unsigned definition){
    const auto* e=survival::find(definition);
    return e?e->radius:0.f;
}
bool choose_native_survival_spawn(PPCContext& c,unsigned definition,const std::vector<NativeSurvivalPoint>& players,const std::vector<NativeSurvivalPoint>& occupied,uint32_t selection,NativeSurvivalPoint& chosen,std::string& error,bool villa_courtyard){
    error.clear();
    const auto* enemy=survival::find(definition);
    const float radius=enemy?enemy->radius:0.f;
    if(!native_survival_resources_ready() || !radius || c.r[13]!=0x802E22A0u ||
       players.empty() || players.size()>8 || occupied.size()>256){
        error="Survival spawn context, resources or participants unavailable";
        return false;
    }
    for(const auto& p:players)if(!point_valid(p)){error="Invalid Survival player position";return false;}
    for(const auto& p:occupied)if(!point_valid(p)){error="Invalid Survival occupied position";return false;}
    std::vector<NativeSurvivalPoint> anchors;
    if(!capture_native_survival_anchors(anchors,error))return false;

    if(villa_courtyard){
        // The two safe campaign starts are on the upper paths. Include
        // the sunken lawn in the same live floor, sight and clearance tests.
        anchors.insert(anchors.end(),{{174,-4,49},{230,-4,50},{185,-4,35},{182,-4,65},{208,-4,50}});
    }
    float clearance=24.f+radius;
    unsigned near=0, far=0, slopes=0, filled=0, wrong_level=0, obscured=0;
    constexpr float max_distance=100.f;
    const auto supported=[&](const NativeSegmentHit& floor){
        const float spread=radius*.75f;
        for(const auto offset:std::array<NativeSurvivalPoint,4>{{
                {spread,0.f,0.f},{-spread,0.f,0.f},{0.f,0.f,spread},{0.f,0.f,-spread}}}){
            auto above=floor.position, below=floor.position;
            above[0]+=offset[0];above[2]+=offset[2];above[1]+=1.5f;
            below[0]+=offset[0];below[2]+=offset[2];below[1]-=1.5f;
            std::optional<NativeSegmentHit> edge;
            if(!native_world_segment(c,above,below,edge,error) || !edge || edge->normal[1]<.725f)
                return false;
        }
        return true;
    };
    std::optional<NativeSurvivalPoint> lower_site;
    const auto candidate_is_valid=[&](NativeSurvivalPoint p){
        if(villa_courtyard && (p[2]<-39.f+radius || p[0]>241.f-radius ||
           (p[0]<158.f+radius && p[2]>41.f && p[2]<59.f)))return false;
        std::array<float,8> distances{};
        bool in_range=false;
        for(unsigned i=0;i<players.size();++i){
            const auto& player=players[i];
            const float dx=p[0]-player[0], dz=p[2]-player[2];
            distances[i]=dx*dx+dz*dz;
            if(distances[i]<clearance*clearance){++near;return false;}
            in_range|=distances[i]<=max_distance*max_distance;
        }
        if(!in_range){++far;return false;}

        auto above=p, below=p;
        above[1]+=2.5f;
        below[1]-=8.f;
        std::optional<NativeSegmentHit> floor;
        if(!native_world_segment(c,above,below,floor,error))return false;
        if(!floor){
            above[1]+=5.5f;
            below[1]-=8.f;
            if(!native_world_segment(c,above,below,floor,error))return false;
        }
        if(!floor || floor->normal[1]<.725f){++slopes;return false;}
        p[1]=floor->position[1]+radius/floor->normal[1]+.05f;

        // Raise flyers only through clear space. Sweep the entire volume,
        // so an arch or ceiling cannot put them on the wrong side of a roof.
        if(enemy->lift>0.f){
            auto air=p;air[1]+=enemy->lift;
            NativeSphereResult airspace;
            if(!native_world_sphere(c,p,air,radius,airspace,error) ||
               distance(airspace.position,air)>.15f){++filled;return false;}
            p=air;
        }

        if(std::any_of(occupied.begin(),occupied.end(),[&](const auto& other){
            return distance(p,other)<2*radius+1.f;
        })){++filled;return false;}

        auto down=p;
        down[1]-=.05f;
        NativeSphereResult volume;
        if(!native_world_sphere(c,p,down,radius,volume,error) || distance(volume.position,p)>.15f){++filled;return false;}

        // A ground enemy needs a reachable target on its floor. Check each
        // survivor so a nearby teammate behind a wall cannot block a spawn.
        bool same_floor=false;
        for(unsigned i=0;i<players.size();++i){
            if(distances[i]>max_distance*max_distance)continue;
            const auto drop=players[i][1]-floor->position[1];
            // Knockback can put the last survivor on a high courtyard ledge.
            // Retain a visible, supported lower site only as a last resort.
            const bool lower=drop>4.f;
            if(drop < -4.f || drop>12.f || (lower && (!villa_courtyard || lower_site)))continue;
            if(!lower)same_floor=true;
            auto target=players[i];
            target[1]+=.5f;
            std::optional<NativeSegmentHit> sight;
            if(!native_world_segment(c,p,target,sight,error))return false;
            if(!sight){
                if(!supported(*floor)){++slopes;return false;}
                if(lower){lower_site=p;continue;}
                chosen=p;
                return true;
            }
        }
        if(same_floor)++obscured;else ++wrong_level;
        return false;
    };

    // Prefer original map markers. Extra sites are fixed relative to those
    // markers, and each is checked against the live floor and collisions.
    const unsigned anchor_count=unsigned(anchors.size());
    constexpr std::array<float,5> rings{8.f,16.f,24.f,36.f,48.f};
    constexpr std::array<float,7> compact_rings{20.f,22.f,24.f,26.f,28.f,30.f,32.f};
    constexpr unsigned directions=16;
    const auto find_site=[&](const auto& search_rings,unsigned max_checks){
        const unsigned site_count=anchor_count*unsigned(search_rings.size())*directions;
        const unsigned search_start=(selection*37u)%site_count;
        // Campaign layouts can have just one suitable start. Alternate
        // authored anchors with nearby validated sites so the whole wave
        // doesn't enter through a single point. Keep both fallback paths.
        auto try_anchors=[&]{
            for(unsigned i=0;i<anchor_count;++i){
                if(candidate_is_valid(anchors[(selection+i)%anchor_count]))return true;
                if(!error.empty())return false;
            }
            return false;
        };
        const bool marker_first=(selection%2)!=0;
        if(marker_first && try_anchors())return true;
        if(!error.empty())return false;
        for(unsigned i=0;i<std::min(max_checks,site_count);++i){
            const unsigned site=(search_start+i*11u)%site_count;
            const unsigned pattern=site/anchor_count;
            auto point=anchors[site%anchor_count];
            const float spread=search_rings[pattern/directions];
            const float angle=6.28318530718f*float(pattern%directions)/float(directions);
            point[0]+=std::sin(angle)*spread;
            point[2]+=std::cos(angle)*spread;
            if(candidate_is_valid(point))return true;
            if(!error.empty())return false;
        }
        return !marker_first && try_anchors();
    };
    if(find_site(rings,160))return true;
    if(!error.empty())return false;

    // Smaller playable areas get a second pass with a shorter stand-off;
    // the sites remain fixed and every living player still has clearance.
    clearance=18.f+radius;
    if(find_site(compact_rings,256))return true;
    if(!error.empty())return false;

    if(lower_site){chosen=*lower_site;return true;}
    error="No grounded map spawn site in reach and clear of all living players (near="+std::to_string(near)+
        " far="+std::to_string(far)+" floor="+std::to_string(slopes)+" occupied="+std::to_string(filled)+
        " wrong_floor="+std::to_string(wrong_level)+" route="+std::to_string(obscured)+")";
    return false;
}
}
