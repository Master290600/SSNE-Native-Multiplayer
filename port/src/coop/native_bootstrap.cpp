#include "native_bootstrap.h"
#include "custom_level_menu.h"
#include "extended_campaign.h"
#include "checkpoint_file.h"
#include "custom_levels_runtime.h"
#include "native_lobby.h"
#include "ssne/exi.h"
#include "ssne/native_party.h"
#include "ssne/native_survival.h"
#include "ssne/game_addresses.h"
#include "ssne/recomp_hooks.h"
#include <algorithm>
#include <cstring>
#include <set>
#include <chrono>
#include <charconv>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <tuple>
#include "ssne/runtime.h"
namespace port::coop {
#include "native_credits.inc"
namespace {
constexpr uint32_t world_link_event=0x80086C20, difficulty_confirm=0x80101200;
PPCFunc original_world_link=nullptr,original_difficulty_confirm=nullptr;
std::optional<bool> solo_selection;
bool coop_extended=false;

std::span<const std::array<float,3>> campaign_start_anchors(){
    const auto current=native_active_level();
    if(!current || !same_campaign_level(*current,"Rlevel1_3"))return {};
    // Praetorian Camp starts in a narrow recess. The entrance passage before
    // the first gate accommodates the extra players from that same start.
    static constexpr std::array<std::array<float,3>,12> passage{{
        {-408.25f,0.f,667.f},{-408.25f,0.f,671.f},{-408.25f,0.f,675.f},
        {-408.25f,0.f,679.f},{-408.25f,0.f,683.f},{-408.25f,0.f,687.f},
        {-408.25f,0.f,691.f},{-408.25f,0.f,695.f},{-406.f,0.f,683.f},
        {-410.5f,0.f,683.f},{-406.f,0.f,691.f},{-410.5f,0.f,691.f}
    }};
    return passage;
}

std::filesystem::path campaign_profile_file(std::string_view suffix){
    const auto card=ssne::exi_memcard_path();
    if(card.empty())return {};
    const auto config=read_native_configuration(native_global_configuration(),"GameSetup.Player1");
    const auto field=config.values.find("GameSetup.Player1.Profile");
    const auto* profile=field==config.values.end()?nullptr:std::get_if<int64_t>(&field->second);
    if(!profile || *profile<0)return {};
    return std::filesystem::u8path(card+".profile-"+std::to_string(*profile)+std::string(suffix));
}

bool solo_campaign_extended(){
    const auto path=campaign_profile_file(".extended");
    if(path.empty())return false;
    std::ifstream saved(path);
    int version=0;return bool(saved>>version) && version==1;
}

void campaign_difficulty_confirm(PPCContext& context){
    if(mem_read32(context.r[13]-0x69d4)<2 && !native_lobby_online() && solo_selection){
        const auto path=campaign_profile_file(".extended");
        if(!path.empty()){
            // Associate the route with the selected profile on its own memory
            // card. The game still owns and writes the actual campaign save.
            if(*solo_selection){
                std::ofstream out(path,std::ios::trunc);
                out<<"1\n";out.close();
                if(!out)ssne::log_message("[extended-campaign] could not save solo route selection");
            }else{
                std::error_code error;std::filesystem::remove(path,error);
                if(error)ssne::log_message("[extended-campaign] could not clear solo route selection");
            }
        }
        solo_selection.reset();
    }
    ssne_call_original(context,difficulty_confirm,original_difficulty_confirm);
}

void campaign_world_link(PPCContext& context){
    const auto original=[&]{ssne_call_original(context,world_link_event,original_world_link);};
    const auto mode=mem_read32(context.r[13]-0x69d4);
    const bool online=native_lobby_online();
    const auto pending_address=context.r[13]-0x69e8;
    if(mem_read32(context.r[4])!=13 || mode>1 || mem_read32(pending_address) ||
       (online ? (!coop_extended || ssne::netplay_local_player()!=0) : !solo_campaign_extended())){
        original();return;
    }
    const auto current=native_active_level();
    if(!current){original();return;}
    const auto stage=extended_campaign_stage(*current);
    if(!stage || stage+1==extended_campaign.end()){original();return;}
    const auto config=mem_read32(context.r[3]+0x54);
    const auto name=mem_read32(config+4);
    const auto end=mem_read16(config+8);
    std::string target;
    if(name>=0x80000000u && name<=ssne::guest_ram_end()-64)
        for(unsigned i=0;i<64 && mem_read8(name+i);++i)target+=char(mem_read8(name+i));
    const auto next=extended_campaign_redirect(*current,target,end==1);
    const auto next_name=next.empty()?0:native_campaign_level_name(next);
    if(next_name){
        struct RestoreLink {
            uint32_t config,name;
            uint16_t end;
            ~RestoreLink(){mem_write32(config+4,name);mem_write16(config+8,end);}
        } restore{config,name,end};
        mem_write32(config+4,next_name);mem_write16(config+8,0);
        ssne::log_message("[extended-campaign] "+*current+" -> "+std::string(next));
        original();
    }else original();
    const auto count=unsigned(stage-extended_campaign.data())+1;
    const auto selected=next_name?next:std::string_view(target);
    if(!mem_read32(pending_address) || !same_campaign_level(selected,stage[1].level) ||
       count!=extended_campaign_unlocked_levels())return;
    const auto path=campaign_profile_file(".extended-progress");
    if(path.empty())return;
    const auto record="1 "+std::to_string(count+1)+"\n";
    try{
        savefile::write_atomic(path,{record.begin(),record.end()});
        ssne::log_message("[extended-campaign] unlocked "+std::string(stage[1].level));
    }catch(const std::exception& e){ssne::log_message("[extended-campaign] progress save failed: "+std::string(e.what()));}
}
}

unsigned extended_campaign_unlocked_levels(){
    const auto path=campaign_profile_file(".extended-progress");
    if(path.empty())return 1;
    std::ifstream saved(path);
    unsigned version=0,count=0;
    return (saved>>version>>count) && version==1 && count>=1 && count<=extended_campaign.size()?count:1;
}

void install_extended_campaign(){
    if(original_world_link)return;
    const auto link=ssne_find_func(world_link_event);
    const auto difficulty=ssne_find_func(difficulty_confirm);
    if(!link || !difficulty || mem_read32(world_link_event)!=0x9421FFE0u)
        throw std::runtime_error("Extended campaign requires the original PAL WorldLink");
    ssne::native_party_set_extra_spawn_anchors(campaign_start_anchors);
    for(auto [address,handler,previous]:{
        std::tuple<uint32_t,PPCFunc,PPCFunc*>{world_link_event,campaign_world_link,&original_world_link},
        std::tuple<uint32_t,PPCFunc,PPCFunc*>{difficulty_confirm,campaign_difficulty_confirm,&original_difficulty_confirm}}){
        const auto installed=*ssne_hook_slot(address);
        *previous=installed?installed:ssne_find_func(address)->func;
        ssne_install_hook(address,handler);
    }
}
void select_extended_solo_campaign(bool extended){solo_selection=extended;}
void cancel_extended_solo_selection(){solo_selection.reset();}
void update_extended_coop_campaign(const Properties& setup){
    const auto mode=setup.find(extended_campaign_property);
    coop_extended=mode!=setup.end() && mode->second==Property(int64_t(1));
}

std::optional<std::string> native_active_level() {
    if(mem_read32(0x80000000u)!=0x47334250u)return std::nullopt;
    const auto level=mem_read32(0x802DACC0);
    if(level<0x80000000u || level>ssne::guest_ram_end()-0x2E0)return std::nullopt;
    // 80167D10 passes the CCString pointer stored at level +2DC to 80159F70.
    auto name=read_native_text(mem_read32(level+0x2DC),64);
    if(!name || name->empty() || std::any_of(name->begin(),name->end(),[](unsigned char c){return !((c>='a'&&c<='z')||(c>='A'&&c<='Z')||(c>='0'&&c<='9')||c=='_');}))return std::nullopt;
    return name;
}
bool activate_native_world_link(PPCContext& context,uint32_t object,std::string& target,std::string& error,bool terminal) {
    auto readable=[](uint32_t p,unsigned n){return p>=0x80000000u && n<=ssne::guest_ram_size() && p<=ssne::guest_ram_end()-n;};
    if(mem_read32(0x80000000u)!=0x47334250u || !readable(object,0x58) || mem_read32(object+0x48)!=0x8020A750u){error="Native WorldLink class unavailable";return false;}
    const auto config=mem_read32(object+0x54);
    if(!readable(config,10) || mem_read16(config+8)!=(terminal?1:0)){error=terminal?"Native WorldLink is not a terminal exit":"Native WorldLink is not a next-level exit";return false;}
    const auto name=mem_read32(config+4);target.clear();
    for(unsigned i=0;i<65;++i){if(!readable(name+i,1)){error="Invalid WorldLink target storage";return false;}auto c=mem_read8(name+i);if(!c)break;target+=char(c);}
    if(target.empty() || target.size()>64 || std::any_of(target.begin(),target.end(),[](unsigned char c){return !((c>='a'&&c<='z')||(c>='A'&&c<='Z')||(c>='0'&&c<='9')||c=='_');})){error="Invalid WorldLink target";return false;}
    const auto* event=ssne_find_func(0x80086C20);
    if(!event || mem_read32(event->address)!=0x9421FFE0u || context.r[13]!=0x802E22A0 || !readable(context.r[1]-0x300,0x300)){error="Native WorldLink context unavailable";return false;}
    // Event 13 is the original script activation, including profile progress and
    // the native results flow. Never bypass it by setting scene/loading flags.
    std::vector<uint8_t> stack(0x300);for(unsigned i=0;i<stack.size();++i)stack[i]=mem_read8(context.r[1]-0x300+i);
    PPCContext call=context;call.msr&=~0x8000u;call.r[1]-=0x100;mem_write32(call.r[1],context.r[1]);
    const auto message=context.r[1]-0x60;
    for(unsigned i=0;i<0x40;i+=4)mem_write32(message+i,0);
    mem_write32(message,13);call.r[3]=object;call.r[4]=message;
    try{ssne_call(call,event->address);}catch(...){for(unsigned i=0;i<stack.size();++i)mem_write8(context.r[1]-0x300+i,stack[i]);throw;}
    for(unsigned i=0;i<stack.size();++i)mem_write8(context.r[1]-0x300+i,stack[i]);return true;
}
bool activate_native_cutscene(PPCContext& context,uint32_t object,std::string& error) {
    auto readable=[](uint32_t p,unsigned n){return p>=0x80000000u && n<=ssne::guest_ram_size() && p<=ssne::guest_ram_end()-n;};
    if(mem_read32(0x80000000u)!=0x47334250u || !readable(object,0x16C) || mem_read32(object+0x48)!=0x80203078u ||
       !readable(mem_read32(object+0x54),0x24) || mem_read32(object+0x60) || mem_read32(object+0x5C)) {
        error="Native cutscene entity unavailable or already active";return false;
    }
    const auto* handler=ssne_find_func(0x80077F74);
    if(!handler || mem_read32(handler->address)!=0x9421FFE0u || context.r[13]!=0x802E22A0 || !readable(context.r[1]-0x300,0x300)) {
        error="Native cutscene event context unavailable";return false;
    }
    std::vector<uint8_t> stack(0x300);for(unsigned i=0;i<stack.size();++i)stack[i]=mem_read8(context.r[1]-0x300+i);
    PPCContext call=context;call.msr&=~0x8000u;call.r[1]-=0x100;mem_write32(call.r[1],context.r[1]);
    const auto message=context.r[1]-0x60;
    for(unsigned i=0;i<0x40;i+=4)mem_write32(message+i,0);
    mem_write32(message,13);call.r[3]=object;call.r[4]=message;
    try{ssne_call(call,handler->address);}catch(...){for(unsigned i=0;i<stack.size();++i)mem_write8(context.r[1]-0x300+i,stack[i]);throw;}
    for(unsigned i=0;i<stack.size();++i)mem_write8(context.r[1]-0x300+i,stack[i]);
    if(!mem_read32(object+0x5C)){error="Original cutscene handler did not queue activation";return false;}
    return true;
}
bool activate_native_music_changer(PPCContext& context,uint32_t object,std::string& error){
    auto readable=[](uint32_t p,unsigned n){return p>=0x80000000u && n<=ssne::guest_ram_size() && p<=ssne::guest_ram_end()-n;};
    const auto* action=ssne_find_func(0x8008123C);
    if(mem_read32(0x80000000u)!=0x47334250u || !readable(object,0x58) || mem_read32(object+0x48)!=0x80206FF0u || !readable(mem_read32(object+0x54),8) || !action || mem_read32(action->address)!=0x9421FFE0u || context.r[13]!=0x802E22A0 || (context.r[1]<0x80001000u || context.r[1]>=ssne::guest_ram_end())){error="Native music changer context unavailable";return false;}
    std::vector<uint8_t> stack(0x400);for(unsigned i=0;i<stack.size();++i)stack[i]=mem_read8(context.r[1]-0x400+i);
    PPCContext call=context;call.msr&=~0x8000u;call.r[1]-=0x100;mem_write32(call.r[1],context.r[1]);call.r[3]=object;
    try{ssne_call(call,action->address);}catch(...){for(unsigned i=0;i<stack.size();++i)mem_write8(context.r[1]-0x400+i,stack[i]);throw;}
    for(unsigned i=0;i<stack.size();++i)mem_write8(context.r[1]-0x400+i,stack[i]);return true;
}
bool activate_native_sound_holder(PPCContext& context,uint32_t object,std::string& error){
    auto readable=[](uint32_t p,unsigned n){return p>=0x80000000u && n<=ssne::guest_ram_size() && p<=ssne::guest_ram_end()-n;};
    const auto* action=ssne_find_func(0x80083610);
    if(mem_read32(0x80000000u)!=0x47334250u || !readable(object,0x6C) || mem_read32(object+0x48)!=0x802087A8u || !readable(mem_read32(object+0x54),0x24) || !action || mem_read32(action->address)!=0x9421FFD0u || context.r[13]!=0x802E22A0 || !readable(context.r[1]-0x600,0x600)){error="Native sound holder context unavailable";return false;}
    std::vector<uint8_t> stack(0x600);for(unsigned i=0;i<stack.size();++i)stack[i]=mem_read8(context.r[1]-0x600+i);
    PPCContext call=context;call.msr&=~0x8000u;call.r[1]-=0x100;mem_write32(call.r[1],context.r[1]);call.r[3]=object;
    try{ssne_call(call,action->address);}catch(...){for(unsigned i=0;i<stack.size();++i)mem_write8(context.r[1]-0x600+i,stack[i]);throw;}
    for(unsigned i=0;i<stack.size();++i)mem_write8(context.r[1]-0x600+i,stack[i]);return true;
}
bool queue_native_offline_menu(PPCContext& context,std::string& error){
    const auto* quit=ssne_find_func(0x80167CD4u);
    if(mem_read32(0x80000000u)!=0x47334250u || !quit || mem_read32(quit->address)!=0x9421FFF8u || context.r[13]!=0x802E22A0u || (context.r[1]<0x80001000u || context.r[1]>=ssne::guest_ram_end())){error="Native menu return unavailable";return false;}
    // Exact Quit action from the original pause menu. It also resets the
    // frontend's scene state and audio; a presentation-only transition does not.
    std::vector<uint8_t> stack(0x400);for(unsigned i=0;i<stack.size();++i)stack[i]=mem_read8(context.r[1]-0x400+i);
    auto call=context;call.msr&=~0x8000u;call.r[1]-=0x200;mem_write32(call.r[1],context.r[1]);
    try{ssne_call(call,quit->address);}catch(...){for(unsigned i=0;i<stack.size();++i)mem_write8(context.r[1]-0x400+i,stack[i]);throw;}
    for(unsigned i=0;i<stack.size();++i)mem_write8(context.r[1]-0x400+i,stack[i]);return true;
}
bool queue_native_coop_presentation(PPCContext& context,uint32_t scene,std::string& error) {
    const auto* change=ssne_find_func(0x80155568);
    if((scene!=3 && scene!=5) || mem_read32(0x80000000u)!=0x47334250u || !change ||
       mem_read32(change->address)!=0x9421FFF8u || context.r[13]!=0x802E22A0u ||
       context.r[1]<0x80001000u || context.r[1]>=ssne::guest_ram_end()) {
        error="Native presentation transition context unavailable";return false;
    }
    std::vector<uint32_t> menus;std::set<uint32_t> visited;
    for(auto gui=mem_read32(0x8028BFA4);gui;gui=mem_read32(gui+8)) {
        if(gui<0x80000000u || gui>ssne::guest_ram_end()-0x90 || !visited.insert(gui).second || menus.size()>=256){error="Invalid native menu chain";return false;}
        if(mem_read32(gui+0x6C))menus.push_back(gui);
    }
    if(!ssne_find_func(0x800F6498) || !ssne_find_func(0x80155BC8)){error="Native menu handlers unavailable";return false;}
    std::vector<uint8_t> stack(0x200);for(unsigned i=0;i<stack.size();++i)stack[i]=mem_read8(context.r[1]-0x200+i);
    PPCContext call=context;call.msr&=~0x8000u;call.r[1]-=0x100;mem_write32(call.r[1],context.r[1]);
    try {
        for(auto gui:menus){auto close=call;close.r[3]=gui;ssne_call(close,0x800F6498);}
        if(mem_read32(context.r[13]-0x6AAC)){auto resume=call;resume.r[3]=0;resume.r[4]=0;ssne_call(resume,0x80155BC8);}
        call.r[3]=scene;call.r[4]=1;ssne_call(call,change->address);
    }catch(...){for(unsigned i=0;i<stack.size();++i)mem_write8(context.r[1]-0x200+i,stack[i]);throw;}
    for(unsigned i=0;i<stack.size();++i)mem_write8(context.r[1]-0x200+i,stack[i]);return true;
}
bool queue_native_coop_level(PPCContext& context,const NativeBootstrapRequest& request,std::string& error) {
    if(mem_read32(0x80000000u)!=0x47334250u){error="Native bootstrap has not been verified for this game revision";return false;}
    if(request.level.empty() || request.level.size()>64 || std::any_of(request.level.begin(),request.level.end(),[](unsigned char c){return !((c>='a'&&c<='z')||(c>='A'&&c<='Z')||(c>='0'&&c<='9')||c=='_');})){error="Invalid native level identifier";return false;}
    if(is_custom_level_alias(request.level) && !verify_custom_level_identity(request.level,request.mode,request.game_setup,error))return false;
    const auto* change=ssne_find_func(0x80155568);
    if(!change || mem_read32(change->address)!=0x9421FFF8u || context.r[13]!=0x802E22A0 || context.r[1]<0x80001000u || context.r[1]>=ssne::guest_ram_end()){error="Native scene transition context unavailable";return false;}
    std::vector<uint32_t> menus;std::set<uint32_t> visited;
    const bool leaving_frontend=mem_read32(ssne::game_address(0x802DB0E0))==3;
    if(leaving_frontend) {
        auto gui=mem_read32(0x8028BFA4);
        while(gui) {
            if(gui<0x80000000 || gui>ssne::guest_ram_end()-0x90 || !visited.insert(gui).second || menus.size()>=256){error="Invalid native menu chain";return false;}
            if(mem_read32(gui+0x6C))menus.push_back(gui);gui=mem_read32(gui+8);
        }
        if(!ssne_find_func(0x800F6498)){error="Native menu close function unavailable";return false;}
        if(!ssne_find_func(0x80155BC8) || mem_read32(0x80155BC8)!=0x9421FFF8u){error="Native menu resume function unavailable";return false;}
    }
    const auto survival=request.game_setup.find("Session.Survival.Active");
    ssne::configure_native_survival(survival!=request.game_setup.end() && survival->second==Property(int64_t(1)));
    const auto rules=native_rules_prefix(request.mode);if(!rules){error="Invalid native multiplayer mode";return false;}
    if(request.mode!=1)ssne::native_party_configure(4);
    auto setup=native_game_setup_fields(request.game_setup);setup[std::string(rules)+".Level"]=request.level;
    if(!write_native_configuration(context,native_global_configuration(),setup,"GameSetup",error))return false;
    // Native game initialization reads the selected mode and its rules, then
    // opens the Level string through 801674F8. Scene 4 is the actual game scene.
    mem_write32(ssne::game_address(0x802DB1BC),request.mode);
    std::vector<uint8_t> stack(0x200);for(unsigned i=0;i<stack.size();++i)stack[i]=mem_read8(context.r[1]-0x200+i);
    PPCContext call=context;call.msr&=~0x8000u;call.r[1]-=0x100;mem_write32(call.r[1],context.r[1]);call.r[3]=4;call.r[4]=1;
    try{
        // Scene transition waits until every native GUI's active-element list
        // is empty. Use the game's actual close routine; do not bypass the gate.
        for(auto gui:menus){PPCContext close=call;close.r[3]=gui;ssne_call(close,0x800F6498);}
        // Additional profile menus pause the scene manager. Their element-list
        // close alone leaves it paused, preventing every game/world update.
        // Finish the native menu exit through the game's own resume handler.
        if(mem_read32(context.r[13]-0x6AAC)) {
            PPCContext resume=call;resume.r[3]=0;resume.r[4]=0;ssne_call(resume,0x80155BC8);
        }
        ssne_call(call,0x80155568);
        // Original Start Game (80101170) transfers ownership back to the
        // scene manager as it leaves the front end. Its destructor releases
        // both registered menu banks and their shared texture references.
        if(leaving_frontend && mem_read32(context.r[13]-0x69F4u) && mem_read32(context.r[13]-0x69F0u))
            mem_write32(context.r[13]-0x69F8u,1);
    }catch(...){for(unsigned i=0;i<stack.size();++i)mem_write8(context.r[1]-0x200+i,stack[i]);throw;}
    for(unsigned i=0;i<stack.size();++i)mem_write8(context.r[1]-0x200+i,stack[i]);return true;
}
}
