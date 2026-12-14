#pragma once
#include <array>

namespace ssne::survival {
// One list for the wave planner, PAL sound preload, model banks and clearance.
// Use the original LevelModels.cfg definition, not the level prototype index.
enum class Bank { China, Rome };
struct Enemy {
    unsigned definition, from_wave;
    Bank bank;
    const char* model;
    float radius;
    float lift=0.f;
};
inline constexpr Enemy roster[]={
    {17,1,Bank::Rome, "dumdumlarge",1.25f},
    { 0,2,Bank::China,"kamikazemarines",1.25f},
    {12,2,Bank::China,"grunt",1.25f},
    {20,2,Bank::Rome, "tweedledumdum",1.5f,3.f},
    {18,3,Bank::China,"kleerknight",1.25f},
    {13,3,Bank::China,"firecracker_grunt",1.25f},
    {14,3,Bank::China,"grenade_grunt",1.25f},
    {22,3,Bank::Rome, "gladiator",2.f},
    {23,4,Bank::Rome, "legionnaireants",1.5f},
    { 5,4,Bank::China,"werebull",3.f},
    {19,4,Bank::China,"tongueharpy",1.5f,3.f},
    { 1,4,Bank::Rome, "kamikazemarinesmkii",1.25f},
    {32,5,Bank::China,"monkeyman",1.25f},
    { 7,5,Bank::China,"scorpions",2.f},
    {10,5,Bank::China,"mecha",2.f},
    {27,5,Bank::Rome, "legionnaireants",1.5f},
    {30,5,Bank::China,"warrior",1.75f},
    { 8,6,Bank::China,"demona",2.f},
    {24,6,Bank::Rome, "chariotharpy",2.5f,3.f},
    {29,6,Bank::China,"templeguardian",2.5f},
    {11,7,Bank::China,"mechb",3.f},
    {33,7,Bank::China,"sorcerer",2.f},
    { 9,8,Bank::China,"demonb",3.5f},
};
inline constexpr const Enemy* find(unsigned definition){
    for(const auto& enemy:roster)if(enemy.definition==definition)return &enemy;
    return nullptr;
}
} // namespace ssne::survival
