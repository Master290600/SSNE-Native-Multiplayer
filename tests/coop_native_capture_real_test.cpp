#include "native_world.h"
#include "native_configuration.h"
#include "ssne/native_entity.h"
#include "ssne/native_party.h"
#include "ssne/runtime.h"
#include <algorithm>
#include <chrono>
#include <fstream>
#include <sstream>
#include <iostream>
#include <cstdlib>
#include <cstring>
using namespace port::coop;
void require(bool ok,const char* message){if(!ok){std::cerr<<message<<'\n';std::exit(1);}}
uint64_t digest(unsigned size){uint64_t hash=14695981039346656037ull;for(unsigned i=0;i<size;++i){hash^=ssne::g_ram[i];hash*=1099511628211ull;}return hash;}
void check_bot_capture(NativeWorld& world){
    const auto full=world.capture(1);
    const auto bots=world.capture_for_bots(1);
    require(full.error.empty(),full.error.c_str());
    require(bots.error.empty(),bots.error.c_str());
    require(full.scene==bots.scene && full.mode==bots.mode && full.epoch==bots.epoch && full.tick==bots.tick,"Bot world identity differs");
    unsigned players=0,enemies=0,pickups=0,fields=0;
    for(const auto& [id,original]:full.entities){
        if(original.kind!=EntityKind::Player && original.kind!=EntityKind::Enemy && original.kind!=EntityKind::Pickup)continue;
        if(original.kind==EntityKind::Player){
            const auto slot=std::get<int64_t>(original.properties.at("player_slot"));
            if(!original.owner.generation || mem_read32(ssne::native_party_registry()+4*slot)!=world.local_address(id)){
                require(!bots.entities.contains(id),"Reserved player was passed to the bot AI");
                continue;
            }
        }
        const auto it=bots.entities.find(id);
        require(it!=bots.entities.end(),"Missing gameplay entity in bot capture");
        const auto& e=it->second;
        require(e.id==original.id && e.kind==original.kind && e.definition==original.definition && e.owner==original.owner,"Bot entity identity differs");
        auto field=[&](const char* key){
            auto a=e.properties.find(key),b=original.properties.find(key);
            require(a!=e.properties.end() && b!=original.properties.end() && a->second==b->second,key);++fields;
        };
        field("position");
        if(e.kind==EntityKind::Player){
            ++players;
            for(auto name:{"armor","health","yaw","pitch","player_slot","camera_frozen","weapon_owned_counts","ammo","ammo_maximum"})field(name);
        }else if(e.kind==EntityKind::Enemy){
            ++enemies;field("health");
            if(original.properties.contains("boss_weakpoints"))field("boss_weakpoints");
        }else{
            ++pickups;field("render_visible");field("pickup_ownership");
        }
    }
    require(players==2 && enemies && pickups && players+enemies+pickups==bots.entities.size(),"Incomplete bot fixture coverage");
    auto measure=[&](bool bot){
        auto start=std::chrono::steady_clock::now();
        auto sample=bot?world.capture_for_bots(1):world.capture(1);
        require(sample.error.empty(),sample.error.c_str());
        return std::chrono::duration<double,std::micro>(std::chrono::steady_clock::now()-start).count();
    };
    std::vector<double> full_us,bot_us;
    for(unsigned i=0;i<101;++i){
        if(i%2){bot_us.push_back(measure(true));full_us.push_back(measure(false));}
        else{full_us.push_back(measure(false));bot_us.push_back(measure(true));}
    }
    std::sort(full_us.begin(),full_us.end());std::sort(bot_us.begin(),bot_us.end());
    std::cout<<"Bot capture parity: "<<players<<" players, "<<enemies<<" enemies, "<<pickups<<" pickups, "<<fields
             <<" gameplay values. Full entities="<<full.entities.size()<<"; full vs bot P50 us="<<full_us[50]
             <<" / "<<bot_us[50]<<"; P95 us="<<full_us[95]<<" / "<<bot_us[95]<<"\n";
}
int main(int argc,char** argv) {
    const bool bot_test=argc==4 && std::string(argv[3])=="--bot-capture";
    require(argc==3 || bot_test,"Pass PAL game_data, real native fixture directory and optionally --bot-capture");
    PPCContext context;std::string error;require(ssne::boot(context,argv[1],error)!=0,error.c_str());
    std::ifstream input(std::string(argv[2])+"/native-capture.ram",std::ios::binary);
    std::vector<uint8_t> ram((std::istreambuf_iterator<char>(input)),{});
    require(ram.size()==0x01800000 || ram.size()==0x04000000,"Real capture RAM size");
    memcpy(ssne::g_ram,ram.data(),ram.size());require(ssne::guest_ram_size()==ram.size(),"Capture active RAM differs");
    if(bot_test){
        std::ifstream party(std::string(argv[2])+"/native-capture-party.bin",std::ios::binary);
        std::vector<uint8_t> bytes((std::istreambuf_iterator<char>(party)),{});
        const bool restored=ssne::native_party_load_state(bytes,error);
        require(restored,error.c_str());
    }
    auto before=digest(unsigned(ram.size()));
    NativeWorld world;
    for(unsigned slot=0;slot<(bot_test?2u:8u);++slot)world.set_player_owner(slot,{slot,1});
    std::ifstream objects(std::string(argv[2])+"/native-capture-objects.csv");std::string row;size_t expected=0;
    uint32_t pickup=0;EntityId pickup_id=0;
    while(std::getline(objects,row)) {
        unsigned long long id;unsigned address,kind,definition;
        require(std::sscanf(row.c_str(),"%llu,%u,%u,%u",&id,&address,&kind,&definition)==4,"Capture metadata malformed");
        (void)id;
        if(kind==unsigned(EntityKind::Enemy))ssne::notify_native_entity({ssne::NativeEntityNotice::Event::CreatedActor,address,definition});
        if(kind==unsigned(EntityKind::Pickup)){ssne::notify_native_entity({ssne::NativeEntityNotice::Event::CreatedPickup,address,definition});pickup=address;}
        ssne::notify_native_entity({ssne::NativeEntityNotice::Event::Registered,address});++expected;
    }
    if(bot_test){
        check_bot_capture(world);
        require(digest(unsigned(ram.size()))==before,"Bot capture altered guest RAM");
        std::cout.flush();std::_Exit(0);
    }
    auto config=read_native_configuration(native_global_configuration(),"GameSetup");
    require(config.error.empty() && config.unsupported==0,"Native config contains unreadable variables");
    require(config.values.size()==34,"Native GameSetup variable count");
    require(std::get<int64_t>(config.values.at("GameSetup.RulesCoop.Difficulty"))==1,"Native integer decoded as float");
    require(std::get<int64_t>(config.values.at("GameSetup.Player3.Profile"))==-1,"Native negative profile value");
    require(std::get<std::string>(config.values.at("GameSetup.RulesCoop.Level"))=="Rlevel1_1","Native level string");
    auto sample=world.capture(1);require(sample.entities.size()==expected && expected>50,"Real native actors omitted");
    unsigned players=0;
    for(const auto& [id,entity]:sample.entities) {
        auto address=world.local_address(id);require(address!=0,"Network ID has no local binding");
        auto xyz=std::get<std::array<float,3>>(entity.properties.at("position"));
        for(unsigned axis=0;axis<3;++axis)require(xyz[axis]==u2f(mem_read32(address+0x20+4*axis)),"Native transform capture differs");
        if(address==pickup)pickup_id=id;
        if(entity.kind!=EntityKind::Player)continue;
        ++players;require(entity.properties.at("respawn_timer")==Property(0.f),"Idle timer leaks uninitialized guest memory");
        const auto& ammo=std::get<std::vector<int64_t>>(entity.properties.at("ammo"));require(ammo.size()==18,"Native ammo slots truncated");
        auto inventory=mem_read32(address+0x5E8);for(unsigned slot=0;slot<18;++slot)require(ammo[slot]==mem_read16(inventory+slot*2),"Native ammo value differs");
    }
    require(players==2,"Real two-player identities");
    require(digest(unsigned(ram.size()))==before,"Read-only adapter altered guest RAM");
    require(pickup_id!=0,"No pickup available to exercise lifetime");
    auto descriptor=std::get<std::array<float,3>>(sample.entities.at(pickup_id).properties.at("position"));
    descriptor[1]-=.008f; // the measured registration/animation timing difference
    ssne::notify_native_entity({ssne::NativeEntityNotice::Event::Spawned,pickup,0,-2,descriptor});
    ssne::notify_native_entity({ssne::NativeEntityNotice::Event::Registered,pickup});
    auto identity=world.capture(2).entities.at(pickup_id);
    require(std::get<std::array<float,3>>(identity.properties.at("spawn_position"))==descriptor,"Registration overwrote the immutable factory spawn descriptor");
    require(std::get<std::array<float,3>>(identity.properties.at("position"))!=descriptor,"Spawn metadata overwrote the live transform");
    require(digest(unsigned(ram.size()))==before,"Spawn identity recording altered native RAM");
    ssne::notify_native_entity({ssne::NativeEntityNotice::Event::Removing,pickup});require(!world.local_address(pickup_id),"Removed address still resolves");
    ssne::notify_native_entity({ssne::NativeEntityNotice::Event::CreatedPickup,pickup,mem_read32(pickup+0x180)});
    ssne::notify_native_entity({ssne::NativeEntityNotice::Event::Registered,pickup});
    sample=world.capture(2);bool fresh=false;for(const auto& [id,entity]:sample.entities)if(world.local_address(id)==pickup){require(id!=pickup_id,"Reused pointer retained old network identity");fresh=true;}
    require(fresh,"New lifetime not indexed");
    ssne::notify_native_entity({ssne::NativeEntityNotice::Event::LevelExit});require(world.capture(3).entities.empty(),"Old level bindings retained");
    std::cout<<"Real engine fixture: "<<expected<<" typed actors, two players, eighteen ammo slots, 34 GameSetup variables, read-only RAM, removal/pointer reuse and level cleanup passed.\n";
    std::cout.flush();std::_Exit(0);
}
