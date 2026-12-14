#pragma once
#include "world_state.h"
#include <algorithm>
#include <array>
#include <cstdint>

namespace port::coop::shop {
enum class Kind { Weapon, Power, Colt, Ammo };
struct Item {
    Kind kind;
    unsigned slot, cost, amount;
    const char* names[3];
};
inline constexpr Item stock[]{
    {Kind::Weapon,3,20,16,{"Double shotgun","Doppelflinte","Fusil double"}},
    {Kind::Weapon,2,30,100,{"Uzi","Uzi","Uzi"}},
    {Kind::Weapon,4,50,200,{"Minigun","Minigun","Minigun"}},
    {Kind::Weapon,6,60,10,{"Rocket launcher","Raketenwerfer","Lance-roquettes"}},
    {Kind::Weapon,5,50,12,{"Grenade launcher","Granatwerfer","Lance-grenades"}},
    {Kind::Weapon,7,60,150,{"Flamethrower","Flammenwerfer","Lance-flammes"}},
    {Kind::Weapon,8,50,10,{"Sniper rifle","Scharfsch\303\274tzengewehr","Fusil de sniper"}},
    {Kind::Weapon,9,80,80,{"Sirian Power Gun","Sirian Power Gun","Canon sirien"}},
    {Kind::Weapon,10,100,5,{"Serious Cannon","Kanone","Canon"}},
    {Kind::Weapon,11,100,1,{"Serious Bomb","Serious Bomb","Serious Bomb"}},
    // Durations in seconds match the full PAL pickup and its HUD gauge.
    // The native HUD starts flashing when only ten seconds remain.
    {Kind::Power,0,20,60,{"Serious Skates","Serious Skates","Serious Skates"}},
    {Kind::Power,1,60,30,{"Invulnerability","Unverwundbar","Invincibilit\303\251"}},
    {Kind::Power,2,40,60,{"Serious Damage","Serious Damage","Serious Damage"}},
};
// Preserve existing order numbers, including the bomb and power-ups.
inline constexpr int weapon_count=10, power_count=3;
inline constexpr int colt_id=std::size(stock), ammo_begin=colt_id+1;
inline constexpr int ammo_count=weapon_count-1; // Serious Bomb is sold individually.
inline constexpr auto items=[]{
    std::array<Item,ammo_begin+ammo_count> catalog{};
    std::copy_n(stock,colt_id,catalog.begin());
    catalog[colt_id]={Kind::Colt,1,20,1,{"Second Colt","Zweiter Colt","Second Colt"}};
    for(int i=0;i<ammo_count;++i){
        auto& refill=catalog[ammo_begin+i];
        refill=stock[i];
        refill.kind=Kind::Ammo;
        refill.cost=10;
    }
    return catalog;
}();
inline constexpr unsigned kill_reward=2, wave_reward=10;
inline constexpr auto key="Session.Survival.Shop";
struct Order {PlayerId player{};uint64_t epoch=0;uint32_t round=0,serial=0,item=0;};
enum Result : int { None, Bought, TooPoor, Unavailable, Disabled, Full };
struct Wallet {
    unsigned balance=0, serial=0;
    Result result=None;
    void credit(uint64_t kills,uint32_t waves){
        constexpr uint64_t cap=999990;
        const auto earned=std::min(kills,cap)*kill_reward + uint64_t(waves)*wave_reward;
        balance=unsigned(std::min(cap,balance+earned));
    }
    template<class Grant>
    bool buy(const Order& order,bool powerups,Grant grant){
        if(!order.serial || order.serial<=serial || order.item>=std::size(items))return false;
        serial=order.serial;
        const auto& item=items[order.item];
        if(item.kind==Kind::Power && !powerups)result=Disabled;
        else if(balance<item.cost)result=TooPoor;
        else if((result=grant(item))==Bought){balance-=item.cost;return true;}
        return false;
    }
};
// Fields travel in the same snapshot as inventory, scoped to one owner generation.
inline constexpr unsigned stride=4;
struct View {
    uint64_t epoch=0;
    unsigned round=0,credits=0,serial=0,result=0;
    bool powerups=false;
};
inline View view(const WorldState& w,PlayerId id){
    auto it=w.mission.find(key);
    if(it==w.mission.end() || id.slot>=max_players || !id.generation)return {};
    const auto* v=std::get_if<std::vector<int64_t>>(&it->second);
    const auto& p=w.players[id.slot];
    const unsigned i=2+stride*id.slot;
    if(!v || v->size()!=2+stride*max_players || (*v)[0]<=0 || uint64_t((*v)[i])!=id.generation ||
       !p.connected || !p.ready || p.spectator || p.afk || p.id!=id)return {};
    return {w.epoch,unsigned((*v)[0]),unsigned((*v)[i+1]),unsigned((*v)[i+2]),unsigned((*v)[i+3]),(*v)[1]!=0};
}
}
