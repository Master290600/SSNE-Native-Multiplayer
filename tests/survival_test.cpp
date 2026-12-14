#include "survival.h"
#include "survival_shop.h"
#include <algorithm>
#include <iostream>
#include <limits>
#include <set>
#include <stdexcept>
using namespace port::coop;
namespace {
unsigned assertions=0;
void require(bool ok,const char* why){++assertions;if(!ok)throw std::runtime_error(why);}
SurvivalObservation party(uint64_t now=0){SurvivalObservation o;o.now_ms=now;o.connected=o.ready=o.alive=3;o.generations[0]=11;o.generations[1]=42;return o;}
void accept(SurvivalController& c,const SurvivalStep& s){for(auto request:s.spawns)require(c.finish_spawn(request.ticket,true),"Native creation confirmation rejected");}
SurvivalState run(unsigned fps){
    SurvivalConfig config;config.countdown_ms=0;SurvivalController c(config);
    for(uint64_t frame=0;frame<=uint64_t(fps)*70;++frame){auto o=party(frame*1000/fps);auto s=c.advance(o);accept(c,s);}
    return c.state();
}
}
int main(){try{
    SurvivalController c;SurvivalObservation none;auto s=c.advance(none);require(s.state.phase==SurvivalPhase::Waiting && s.spawns.empty(),"Empty server started Survival");
    auto o=party(1000);s=c.advance(o);require(s.state.phase==SurvivalPhase::Countdown && s.state.phase_remaining_ms==5000,"Round countdown did not start on readiness");
    o.now_ms=5999;s=c.advance(o);require(s.spawns.empty() && s.state.phase_remaining_ms==1,"Round spawned before countdown elapsed");
    o.now_ms=6500;s=c.advance(o);require(s.state.phase==SurvivalPhase::Running && s.state.survival_ms==500 && s.state.wave==1,"Countdown overshoot changed survival clock");
    require(s.state.members==3 && s.state.playing_mask==3 && s.spawns.size()==1 && s.spawns.front().definition==17,"Round membership or bounded first spawn burst failed");
    require(c.playing(0,11) && !c.playing(0,12) && !c.playing(8,11),"Generation/slot check lost ownership");
    const auto ticket=s.spawns[0].ticket;const auto quota=s.state.quota_remaining;
    require(c.finish_spawn(ticket,false) && c.state().quota_remaining==quota && c.state().total_spawned==0,"Failed native spawn consumed quota");
    require(!c.finish_spawn(ticket,true) && !c.finish_spawn(0,true),"Duplicate/unknown spawn confirmation accepted");
    require(c.advance(party(6999)).spawns.empty(),"Opening enemies spawned in a burst");
    o.now_ms=7000;o.connected=o.ready=o.alive=7;o.generations[2]=7;s=c.advance(o);
    require(s.state.members==3 && s.state.playing_mask==3 && s.state.waiting_mask==4,"Late joiner received an extra life in an active round");
    o.now_ms=7100;o.alive=6;s=c.advance(o);require(s.state.playing_mask==2 && s.state.eliminated_mask==1,"A dead player was not eliminated");
    o.now_ms=7200;o.alive=7;s=c.advance(o);require(s.state.playing_mask==2,"Native automatic respawn bypassed one-life rule");
    o.now_ms=7300;o.generations[1]=43;s=c.advance(o);require(s.state.phase==SurvivalPhase::Defeat && s.state.playing_mask==0 && s.state.waiting_mask==7,"Reconnected slot inherited an old generation's life");
    require(s.state.phase_remaining_ms==15000 && !s.restart_due,"Defeat restart countdown not automatic");
    const auto best=s.state.best_ms;o.now_ms=22299;s=c.advance(o);require(!s.restart_due && s.state.phase_remaining_ms==1,"Restart issued early");
    o.now_ms=22300;s=c.advance(o);require(s.restart_due && s.spawns.empty(),"AFK-safe round restart signal missing");
    c.restart(o.now_ms);require(c.state().round==2 && c.state().best_ms==best && c.state().total_spawned==0,"Round restart lost best time or retained spawns");
    s=c.advance(o);require(s.state.phase==SurvivalPhase::Countdown,"Late joiners did not become eligible for the next round");

    SurvivalConfig immediate;immediate.countdown_ms=0;immediate.alive_cap=4;SurvivalController bounded(immediate);o=party();o.live_enemies=3;s=bounded.advance(o);
    require(s.spawns.size()==1,"Spawn burst exceeded active-enemy budget");accept(bounded,s);require(bounded.state().active_enemies==4,"Successful spawn missing from immediate budget");
    o.now_ms=1000;o.live_enemies=4;s=bounded.advance(o);require(s.spawns.empty(),"Active-enemy cap exceeded");
    o.now_ms=30001;s=bounded.advance(o);require(s.state.wave==2 && s.spawns.empty() && s.state.quota_remaining>0,"Living/stuck enemies prevented timed wave progression");
    o.now_ms=60001;s=bounded.advance(o);require(s.state.wave==3,"Wave clock depended on clearing an encounter");
    auto frozen=bounded.state();o.now_ms=50;o.alive=0;s=bounded.advance(o);require(s.state.survival_ms==frozen.survival_ms && s.state.playing_mask==frozen.playing_mask,"Regressed clock changed round state");
    o=party(60000000);o.live_enemies=0;s=bounded.advance(o);require(s.spawns.size()<=2,"A long stall created an unbounded spawn catch-up burst");
    const auto stale=s.spawns.empty()?0:s.spawns.front().ticket;o.now_ms+=1000;bounded.advance(o);require(!bounded.finish_spawn(stale,true),"Stale factory confirmation affected a later tick");

    SurvivalController retry(immediate);o=party();std::set<unsigned> retry_types;unsigned failures=0;
    for(unsigned n=0;n<80;++n){o.now_ms=n*1000;auto r=retry.advance(o);for(auto request:r.spawns){retry_types.insert(request.definition);require(retry.finish_spawn(request.ticket,false),"Spawn retry acknowledgement failed");++failures;}}
    require(failures>20 && retry.state().total_spawned==0 && retry.state().quota_remaining>0 && retry_types.size()>1,"An unavailable enemy type permanently starved the spawn queue");
    SurvivalController live_rules(immediate);o=party();auto pending=live_rules.advance(o);
    const auto original_quota=live_rules.state().quota_remaining;const auto original_clock=live_rules.state().survival_ms;
    live_rules.set_enemy_multiplier(3);require(live_rules.config().enemy_multiplier==3 && live_rules.state().quota_remaining==original_quota*3,"Increasing live enemy factor did not add future quota");
    require(live_rules.finish_spawn(pending.spawns.front().ticket,true),"Live rule change invalidated an authorized factory ticket");
    live_rules.set_enemy_multiplier(1);require(live_rules.state().quota_remaining==original_quota-1 && live_rules.state().active_enemies==1,"Decreasing live enemy factor removed a live actor or retained excess quota");
    live_rules.set_enemy_multiplier(999);require(live_rules.config().enemy_multiplier==5 && live_rules.state().quota_remaining==original_quota*5-1,"Live enemy factor bypassed x5 bound");
    live_rules.set_enemy_multiplier(0);require(live_rules.config().enemy_multiplier==1 && live_rules.state().survival_ms==original_clock && live_rules.state().members==3 && live_rules.state().round==1,"Live rule change reset round, time or membership");
    o.now_ms=120000;live_rules.advance(o);live_rules.set_enemy_multiplier(5);require(live_rules.state().quota_remaining<=192,"Live factor removed maximum wave quota bound");
    SurvivalConfig chain_config;chain_config.countdown_ms=0;chain_config.spawn_ms=500;
    chain_config.chain_waves=true;SurvivalController chain(chain_config);
    auto single=party();single.connected=single.ready=single.alive=1;
    auto classic_config=chain_config;classic_config.chain_waves=false;
    SurvivalController classic(classic_config);
    for(unsigned time=0;time<=17500;time+=3500){
        single.now_ms=time;
        const auto batch=chain.advance(single);accept(chain,batch);
        accept(classic,classic.advance(single));
        single.live_enemies+=unsigned(batch.spawns.size());
    }
    require(single.live_enemies==6 && chain.state().quota_remaining==0,"First wave did not finish releasing its quota");
    single.now_ms=20499;s=chain.advance(single);
    require(s.state.wave==1 && s.state.wave_remaining_ms==1,"Chains ignored the minimum wave length");
    single.now_ms=20500;s=chain.advance(single);
    require(s.state.wave==2 && !s.spawns.empty() && s.state.active_enemies==6,"Next wave did not overlap its living predecessors");
    require(classic.advance(single).state.wave==1,"Default mode started an early wave");
    accept(chain,s);chain.set_chain_waves(false);
    single.now_ms=29999;require(chain.advance(single).state.wave==2,"Turning the option off rolled the wave back");
    single.now_ms=30000;require(classic.advance(single).state.wave==2,"Default wave boundary moved");

    SurvivalController at_cap(chain_config);single.now_ms=0;single.live_enemies=0;
    for(unsigned time=0;time<=17500;time+=3500){
        single.now_ms=time;const auto batch=at_cap.advance(single);accept(at_cap,batch);
        single.live_enemies+=unsigned(batch.spawns.size());
    }
    single.now_ms=20500;single.live_enemies=chain_config.alive_cap;s=at_cap.advance(single);
    require(s.state.wave==1 && s.spawns.empty(),"Chaining ignored the live enemy cap");
    single.now_ms=20501;--single.live_enemies;s=at_cap.advance(single);
    require(s.state.wave==2 && s.spawns.size()==1,"Chained wave did not respect remaining spawn capacity");

    SurvivalController unfinished(chain_config);single.now_ms=0;single.live_enemies=0;
    for(unsigned time=0;time<=14000;time+=3500){
        single.now_ms=time;const auto batch=unfinished.advance(single);accept(unfinished,batch);
        single.live_enemies+=unsigned(batch.spawns.size());
    }
    single.now_ms=21000;s=unfinished.advance(single);
    require(s.state.wave==1 && s.spawns.size()==1,"Early transition discarded remaining spawns");
    accept(unfinished,s);single.live_enemies+=1;
    single.now_ms=23999;s=unfinished.advance(single);
    require(s.state.wave==1 && s.state.wave_remaining_ms==1,"Chains ignored the pause after a delayed spawn");
    single.now_ms=24000;s=unfinished.advance(single);
    require(s.state.wave==2,"Late final spawn blocked the next wave");

    SurvivalController intro(classic_config);single.now_ms=0;single.live_enemies=0;
    for(unsigned time=0;time<30000;time+=100){
        single.now_ms=time;const auto batch=intro.advance(single);
        const bool due=time%3500==0 && time<=17500;
        require(batch.spawns.size()==unsigned(due),"Unexpected opening cadence");
        accept(intro,batch);
    }
    const auto slow=run(30),fast=run(240);require(slow.wave==fast.wave && slow.survival_ms==fast.survival_ms && slow.total_spawned==fast.total_spawned,"Wave/round policy changes with display sampling rate");
    require(slow.wave==3 && slow.survival_ms==70000,"Elapsed survival time or wave count incorrect");
    std::set<unsigned> allowed(survival_enemy_roster().begin(),survival_enemy_roster().end());
    require(allowed.size()==23 && allowed.contains(17) && allowed.contains(20) && allowed.contains(22) && !allowed.contains(15) && !allowed.contains(2) && !allowed.contains(41) && !allowed.contains(42),"Survival roster contains story actors or bosses");
    for(unsigned seed=0;seed<64;++seed){
        std::set<unsigned> seen;
        for(unsigned wave=1;wave<=8;++wave){
            for(unsigned i=0;i<7;++i)seen.insert(survival_enemy_for(seed,wave,i));
            if(wave==2)require(seen.contains(20),"Flying Dum Dum not introduced");
            if(wave==3)require(seen.contains(22),"Gladiator not introduced");
        }
        require(seen==allowed,"Some Survival enemies never enter the wave rotation");
    }
    std::set<std::set<unsigned>> first_packs;
    for(unsigned seed=0;seed<128;++seed){
        std::set<unsigned> first;
        for(unsigned i=0;i<6;++i)require(survival_enemy_for(seed,1,i)==17,"Opening wave must only contain Dum Dums");
        for(unsigned i=0;i<5;++i)first.insert(survival_enemy_for(seed,3,i));
        require(first.size()==5,"First pack repeated an enemy");
        first_packs.insert(first);
        for(unsigned wave=2;wave<=10;++wave)for(unsigned i=1;i<40;++i)
            require(survival_enemy_for(seed,wave,i)!=survival_enemy_for(seed,wave,i-1),"Consecutive duplicate in spawn plan");
    }
    require(first_packs.size()>1,"Later waves have a fixed roster");
    shop::Wallet wallet;
    shop::Order order{{},1,1,1,0};
    unsigned grants=0;
    auto give=[&](const auto&){++grants;return shop::Bought;};
    require(!wallet.buy(order,true,give) && !grants,"Purchased without credits");
    wallet.credit(1,0);
    require(wallet.balance==2,"A personal kill should pay two credits");
    wallet.credit(0,1);
    require(wallet.balance==12,"Surviving a wave should pay ten credits even without a kill");
    wallet.credit(0,0);
    require(wallet.balance==12,"An unchanged wave must not pay again");
    wallet.credit(4,2);
    require(wallet.balance==40,"Simultaneous kills and wave rewards must add up");
    shop::Wallet capped;
    capped.credit(UINT64_MAX,UINT32_MAX);
    require(capped.balance==999990,"Reward overflow bypassed wallet cap");
    ++order.serial;
    require(wallet.buy(order,true,give) && wallet.balance==20,"Purchase amount incorrect");
    require(!wallet.buy(order,true,give) && grants==1,"Duplicate order applied twice");
    order.item=shop::weapon_count;++order.serial;
    require(!wallet.buy(order,false,give) && wallet.balance==20,"Disabled power-up sold");
    ++order.serial;
    require(!wallet.buy(order,true,[](auto){return shop::Full;}) && wallet.balance==20,"Full inventory charged");
    ++order.serial;
    require(wallet.buy(order,true,give) && grants==2 && !wallet.balance,"Power-up purchase failed");
    ++order.serial;order.item=999;
    require(!wallet.buy(order,true,give) && grants==2,"Invalid item accepted");
    // A shop purchase must start with the same full meter as a PAL pickup.
    constexpr unsigned full_seconds[]{60,30,60};
    for(unsigned i=0;i<std::size(full_seconds);++i){
        order.item=shop::weapon_count+i;
        ++order.serial;
        require(capped.buy(order,true,[&](const shop::Item& item){
            require(item.kind==shop::Kind::Power && item.slot==i && item.amount==full_seconds[i],
                    "Shop power-up granted a partial HUD meter");
            return shop::Bought;
        }),"Shop power-up purchase rejected");
    }
    require(shop::items[9].slot==11 && shop::items[10].kind==shop::Kind::Power,
            "Existing shop order IDs changed");
    shop::Wallet buyer;
    buyer.credit(0,3);
    order.item=shop::colt_id;++order.serial;
    require(buyer.buy(order,false,[](auto item){
        return item.kind==shop::Kind::Colt && item.slot==1?shop::Bought:shop::Unavailable;
    }) && buyer.balance==10,"Second Colt price or purchase depends on power-ups");
    for(int i=0;i<shop::ammo_count;++i){
        order.item=shop::ammo_begin+i;++order.serial;
        const auto& ammo=shop::items[order.item];
        require(ammo.kind==shop::Kind::Ammo && ammo.slot==shop::items[i].slot &&
                ammo.slot>1 && ammo.slot<11 && ammo.amount==shop::items[i].amount &&
                ammo.cost==10 && ammo.cost<shop::items[i].cost,"Invalid refill product");
        require(!buyer.buy(order,false,[](auto){return shop::Unavailable;}) && buyer.balance==10,
                "Unowned refill charged");
        ++order.serial;
        require(!buyer.buy(order,false,[](auto){return shop::Full;}) && buyer.balance==10,
                "Full ammo reserve charged");
    }
    ++order.serial;
    require(buyer.buy(order,false,give) && buyer.balance==0,"Refill charged the weapon price");
    bool seed_changes=false;
    for(uint32_t wave:{1u,2u,8u,100000u})for(uint32_t i=0;i<200;++i){const auto enemy=survival_enemy_for(123,wave,i);require(allowed.contains(enemy),"Unknown enemy escaped finite survival roster");require(enemy==survival_enemy_for(123,wave,i),"Survival enemy sequence is nondeterministic");if(wave==1)require(enemy==17,"Heavy enemies appeared in the first wave");seed_changes|=enemy!=survival_enemy_for(321,wave,i);}
    require(seed_changes,"Distinct round seeds do not change encounters");
    SurvivalController wide(immediate);o=party();o.connected=o.ready=o.alive=1;o.generations[0]=(uint64_t(1)<<40)|11;
    s=wide.advance(o);require(wide.playing(0,o.generations[0]) && !wide.playing(0,11),"64-bit player generation was truncated");
    o.now_ms=100;o.generations[0]=11;s=wide.advance(o);require(s.state.phase==SurvivalPhase::Defeat,"High-generation slot reused a low-generation life");
    SurvivalController loading;auto prestart=party();prestart.ready=1;
    s=loading.advance(prestart);require(s.state.phase==SurvivalPhase::Waiting && s.spawns.empty(),"A slow connected prestart player was excluded by the countdown");
    prestart.now_ms=9000;s=loading.advance(prestart);require(s.state.phase==SurvivalPhase::Waiting,"Prestart loading timeout incorrectly started a round");
    prestart.ready=3;s=loading.advance(prestart);require(s.state.phase==SurvivalPhase::Countdown && s.state.phase_remaining_ms==5000,"Ready players did not receive a complete countdown");
    prestart.now_ms=12000;prestart.ready=1;s=loading.advance(prestart);require(s.state.phase==SurvivalPhase::Waiting && s.spawns.empty(),"A renewed load did not hold a complete countdown");
    prestart.now_ms=13000;prestart.ready=3;s=loading.advance(prestart);require(s.state.phase==SurvivalPhase::Countdown && s.state.phase_remaining_ms==5000,"Returning ready players did not receive a full countdown");
    prestart.now_ms=18000;s=loading.advance(prestart);require(s.state.phase==SurvivalPhase::Running && s.state.members==3,"A prestart participant was forced to spectate after loading");
    SurvivalController placement;
    auto blocked=party(200);
    blocked.alive=1;
    s=placement.advance(blocked);
    require(s.state.phase==SurvivalPhase::Waiting && s.spawns.empty(),"Network readiness overrode pending native placement");
    blocked.now_ms=5500;
    blocked.alive=3;
    s=placement.advance(blocked);
    require(s.state.phase==SurvivalPhase::Countdown && s.state.phase_remaining_ms==5000,"Late native placement skipped the complete countdown");
    blocked.now_ms=9500;
    blocked.alive=1;
    s=placement.advance(blocked);
    require(s.state.phase==SurvivalPhase::Waiting && s.state.playing_mask==0,"Lost native life did not stop the countdown");
    blocked.now_ms=13000;
    blocked.alive=3;
    s=placement.advance(blocked);
    require(s.state.phase==SurvivalPhase::Countdown && s.state.phase_remaining_ms==5000,"Restored native placement inherited a stale countdown");
    blocked.now_ms=18000;
    s=placement.advance(blocked);
    require(s.state.phase==SurvivalPhase::Running && s.state.playing_mask==3,"Placed participant did not receive a life");
    SurvivalController watching;prestart=party();prestart.ready=1;prestart.voluntary_spectators=2;s=watching.advance(prestart);require(s.state.phase==SurvivalPhase::Countdown,"An intentional spectator blocked a round");
    prestart.now_ms=5000;s=watching.advance(prestart);require(s.state.phase==SurvivalPhase::Running && s.state.members==1,"An intentional spectator received a survival life");
    SurvivalController departed;prestart=party();prestart.ready=1;departed.advance(prestart);prestart.now_ms=1000;prestart.connected=1;s=departed.advance(prestart);require(s.state.phase==SurvivalPhase::Countdown,"A disconnected prestart player blocked a round forever");
    SurvivalConfig malformed;malformed.wave_ms=0;malformed.spawn_ms=0;malformed.alive_cap=999;malformed.enemy_multiplier=99;SurvivalController safe(malformed);
    require(safe.config().wave_ms>=1000 && safe.config().spawn_ms>=50 && safe.config().alive_cap<=48 && safe.config().enemy_multiplier==5,"Malformed session rules removed bounded-work limits");
    o=party();o.generations={};s=safe.advance(o);require(s.state.phase==SurvivalPhase::Waiting,"Unowned players started a round");
    o=party();o.voluntary_spectators=3;s=safe.advance(o);require(s.state.phase==SurvivalPhase::Waiting,"Spectators counted as playing survivors");
    std::cout<<"Survival policy passed "<<assertions<<" assertions: one life, generations, late join, timed pressure, native confirmations, bounded spawning and frame-independent time.\n";
}catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}}
