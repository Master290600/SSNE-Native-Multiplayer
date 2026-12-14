#pragma once
#include "native_configuration.h"
#include "native_main_online.h"
#include "native_online_setup.h"
#include <array>
#include <map>
#include <string>

namespace port::coop::survival_setup_native {
inline constexpr unsigned root_id=0x64, start_id=0x6a, map_id=0x6b;
inline constexpr unsigned names_label=0x74, names_enum=0x75;
inline constexpr unsigned difficulty_label=0x16a, difficulty_enum=0x16b, chain_enum=0x171, chain_label=0x172, shop_enum=0x173, shop_label=0x174;
struct Entry {
    uint32_t root=0, label=0, choice=0, chain_label_node=0, chain_choice=0, shop_label_node=0, shop_choice=0;
    uint32_t start_previous=0, original_children=0;
    uint16_t original_count=0;
    float start_y=0.f;
    std::array<float,6> original_y{};
    bool active=false;
    std::array<uint32_t,4> flags{};
    std::string chain_caption, shop_caption;
};
inline std::map<uint32_t,Entry> entries;
inline uint32_t call(PPCContext& base,uint32_t fn,uint32_t a=0,uint32_t b=0,uint32_t d=0,uint32_t e=0,uint32_t f=0){
    auto c=base;c.r[1]-=0x100;c.msr&=~0x8000u;mem_write32(c.r[1],base.r[1]);c.r[3]=a;c.r[4]=b;c.r[5]=d;c.r[6]=e;c.r[7]=f;ssne_call(c,fn);return c.r[3];
}
inline uint32_t item(PPCContext& c,uint32_t gui,unsigned id){return call(c,0x800f6030,gui,id);}
inline void visibility(PPCContext& c,uint32_t node,bool shown){
    if(!node)return;const auto desc=mem_read32(node+0x1c);const auto flags=mem_read32(desc+0xc);
    mem_write32(desc+0xc,shown?flags&~0x30u:flags|0x30u);
    if(shown && (flags&0x20u))call(c,0x800fa3cc,node);
}
inline void set_text(PPCContext& c,uint32_t node,uint32_t scratch,const std::string& text){
    if(!node)return;for(unsigned i=0;i<=text.size() && i<64;++i)mem_write8(scratch+i,i<text.size()?uint8_t(text[i]):0);
    const auto vt=mem_read32(node+0x5c);call(c,mem_read32(vt+0x74),node+int16_t(mem_read16(vt+0x70)),scratch);
}
inline void set_y(uint32_t node,float y){
    const auto descriptor=mem_read32(node+0x1c);
    online_setup_native::position(node,u2f(mem_read32(descriptor+0x2c)),y);
}
// The GUI owns this scratch space: difficulty descriptors 0..191, child IDs
// 192..319, chain descriptors 320..511, captions 512..575, shop descriptors 576..767.
inline bool prepare(PPCContext& c,uint32_t gui,uint32_t scratch,bool enabled,const std::string& title,
                    const std::string& chain_caption,bool chain_enabled,const std::string& shop_caption,bool shop_enabled){
    using main_exit_native::readable;
    const auto root=item(c,gui,root_id);if(!readable(root,0x60) || !readable(scratch,768))return false;
    auto found=entries.find(gui);if(found!=entries.end() && found->second.root!=root)entries.erase(found);
    const auto desc=mem_read32(root+0x1c);
    const auto start=item(c,gui,start_id);
    if(!readable(start,0x60) || !readable(desc,0x48))return false;
    if(!enabled){
        found=entries.find(gui);if(found==entries.end())return true;auto& entry=found->second;
        if(entry.active){
            set_y(start,entry.start_y);
            for(unsigned i=0;i<6;++i)if(auto n=item(c,gui,0x70+i))set_y(n,entry.original_y[i]);
            if(entry.start_previous)main_online_native::place_after(root,start,entry.start_previous);
            mem_write32(desc+0x44,entry.original_children);
            mem_write16(desc+6,entry.original_count);
            for(unsigned i=0;i<4;++i)if(const auto node=item(c,gui,0x6c+i)){const auto desc=mem_read32(node+0x1c);mem_write32(desc+0xc,(mem_read32(desc+0xc)&~0x30u)|entry.flags[i]);}
            if(const auto name=item(c,gui,0x69)){const auto desc=mem_read32(name+0x1c),vt=mem_read32(name+0x5c);call(c,mem_read32(vt+0x7c),name+int16_t(mem_read16(vt+0x78)),mem_read32(desc+0x4c));}
        }
        visibility(c,entry.label,false);visibility(c,entry.choice,false);visibility(c,entry.chain_label_node,false);visibility(c,entry.chain_choice,false);visibility(c,entry.shop_label_node,false);visibility(c,entry.shop_choice,false);entry.active=false;return true;
    }
    auto& entry=entries[gui];if(!entry.root)entry.root=root;
    if(!entry.active)for(unsigned i=0;i<4;++i)if(const auto node=item(c,gui,0x6c+i))entry.flags[i]=mem_read32(mem_read32(node+0x1c)+0xc)&0x30u;
    const auto definitions=mem_read32(c.r[13]-0x542c);
    for(unsigned i=0;i<2;++i){
        const auto id=i?difficulty_enum:difficulty_label,original=i?0x5fu:0x5eu;auto node=item(c,gui,id);
        if(!node){
            const auto source=mem_read32(definitions+original*4),desc=scratch+i*96;
            if(!readable(source,i?96:88))return false;
            for(unsigned k=0;k<(i?96u:88u);++k)mem_write8(desc+k,mem_read8(source+k));
            mem_write16(desc+2,id);mem_write16(desc+4,root_id);mem_write16(desc+6,0);mem_write16(desc+8,0);mem_write16(desc+0xa,i?difficulty_label:0xffff);mem_write32(desc+0x44,0);mem_write32(desc+0x48,0);mem_write32(desc+0x30,f2u(40.f));
            node=call(c,0x800f5940,desc,gui,root);if(!node)return false;
            call(c,0x800fa3cc,node);
            if(i)call(c,0x800f6c14,gui,gui,id,14,0x800ff15c);
        }
        if(i)entry.choice=node;else entry.label=node;
        visibility(c,node,true);if(!i){const auto desc=mem_read32(node+0x1c);mem_write32(desc+0xc,mem_read32(desc+0xc)|0x10u);}
    }
    const auto names=item(c,gui,names_enum);
    if(!readable(names,0x60))return false;
    const auto names_desc=mem_read32(names+0x1c);
    const auto previous_row=item(c,gui,names_enum-2);
    if(!readable(previous_row,0x60))return false;
    const auto previous_desc=mem_read32(previous_row+0x1c);
    if(!readable(names_desc,0x34) || !readable(previous_desc,0x34))return false;
    // Distribute the extra row across the original difficulty gap and
    // five intervals. Preserve space for the controller footer at all aspects.
    if(!entry.active)for(unsigned i=0;i<6;++i){
        const auto n=item(c,gui,0x70+i);
        if(!n)return false;
        entry.original_y[i]=u2f(mem_read32(mem_read32(n+0x1c)+0x30));
    }
    const float step=entry.original_y[5]-entry.original_y[3],pitch=.94f*step;
    for(unsigned i=0;i<6;++i)set_y(item(c,gui,0x70+i),entry.original_y[i]-.52f*step+(i/2)*(pitch-step));
    const float chain_y=entry.original_y[5]-.52f*step+2*(pitch-step)+pitch;
    if(!entry.active){
        entry.start_previous=mem_read32(start+0xc);
        entry.start_y=u2f(mem_read32(mem_read32(start+0x1c)+0x30));
        entry.original_children=mem_read32(desc+0x44);
        entry.original_count=mem_read16(desc+6);
    }
    auto toggle_row=[&](unsigned label,unsigned selector,uint32_t& label_node,uint32_t& choice,
                        unsigned offset,float y,unsigned text_offset,std::string& cached,
                        const std::string& caption,bool selected){
        for(unsigned i=0;i<2;++i){
            auto& node=i?choice:label_node;
            const unsigned id=i?selector:label,original=i?names_enum:names_label;
            if(!node){
                const auto source=mem_read32(definitions+original*4),copy=scratch+offset+i*96;
                const unsigned size=i?96:88;
                if(!readable(source,size))return false;
                for(unsigned k=0;k<size;++k)mem_write8(copy+k,mem_read8(source+k));
                mem_write16(copy+2,id);
                mem_write16(copy+4,root_id);
                mem_write16(copy+6,0);
                mem_write16(copy+8,0);
                mem_write16(copy+0xa,i?label:0xffff);
                mem_write32(copy+0x30,f2u(y));
                // Keep the stock Off/On text and arrow geometry, without sharing
                // the configuration binding of the player names selector.
                mem_write32(copy+0x40,0);
                mem_write32(copy+0x44,0);
                mem_write32(copy+0x48,0);
                if(!i)mem_write32(copy+0x4c,0);
                node=call(c,0x800f5940,copy,gui,root);
                if(!node)return false;
                call(c,0x800fa3cc,node);
                if(i){
                    call(c,0x800f6c14,gui,gui,id,14,0x800ff15c);
                    call(c,0x800f6c14,gui,gui,id,22,0x800ff15c);
                }
            }
            visibility(c,node,true);
        }
        const auto label_desc=mem_read32(label_node+0x1c);
        mem_write32(label_desc+0xc,mem_read32(label_desc+0xc)|0x10u);
        if(!entry.active || cached!=caption){
            set_text(c,label_node,scratch+text_offset,caption);
            cached=caption;
        }
        if(mem_read32(choice+0xd0)!=unsigned(selected))
            call(c,0x800f15d0,choice,unsigned(selected));
        return true;
    };
    if(title.size()>=16 || chain_caption.size()>=32 || shop_caption.size()>=16)return false;
    if(!toggle_row(chain_label,chain_enum,entry.chain_label_node,entry.chain_choice,320,chain_y,528,
                   entry.chain_caption,chain_caption,chain_enabled) ||
       !toggle_row(shop_label,shop_enum,entry.shop_label_node,entry.shop_choice,576,chain_y+pitch,560,
                   entry.shop_caption,shop_caption,shop_enabled))return false;
    const auto children=entry.original_children;
    const auto count=entry.original_count;
    std::array<uint32_t,32> ids{};
    if(count>ids.size()-6 || !readable(children,count*4))return false;
    unsigned used=0;
    for(unsigned i=0;i<count;++i){
        const auto id=mem_read32(children+i*4);
        if(id==start_id)continue;
        ids[used++]=id;
        if(id==map_id){ids[used++]=difficulty_label;ids[used++]=difficulty_enum;}
        if(id==names_enum){ids[used++]=chain_label;ids[used++]=chain_enum;ids[used++]=shop_label;ids[used++]=shop_enum;ids[used++]=start_id;}
    }
    if(!main_online_native::place_after(root,entry.label,item(c,gui,map_id)) ||
       !main_online_native::place_after(root,entry.choice,entry.label) ||
       !main_online_native::place_after(root,entry.chain_label_node,names) ||
       !main_online_native::place_after(root,entry.chain_choice,entry.chain_label_node) ||
       !main_online_native::place_after(root,entry.shop_label_node,entry.chain_choice) ||
       !main_online_native::place_after(root,entry.shop_choice,entry.shop_label_node) ||
       !main_online_native::place_after(root,start,entry.shop_choice))return false;
    set_y(start,chain_y+2*pitch);
    for(unsigned i=0;i<used;++i)mem_write32(scratch+192+i*4,ids[i]);
    mem_write32(desc+0x44,scratch+192);
    mem_write16(desc+6,uint16_t(used));
    for(unsigned i=0;i<4;++i)visibility(c,item(c,gui,0x6c+i),false);
    set_text(c,item(c,gui,0x69),scratch+512,title);
    const auto config=read_native_configuration(native_global_configuration(),"GameSetup.RulesCoop.Difficulty");
    if(const auto field=config.values.find("GameSetup.RulesCoop.Difficulty");field!=config.values.end())if(const auto value=std::get_if<int64_t>(&field->second);value && *value>=0 && *value<=3)call(c,0x800f15d0,entry.choice,unsigned(*value));
    entry.active=true;return true;
}
inline bool changed(PPCContext& c,uint32_t gui){
    const auto found=entries.find(gui);if(found==entries.end() || !found->second.active)return false;
    const auto node=item(c,gui,difficulty_enum);if(node!=found->second.choice || !node)return false;
    const auto value=mem_read32(node+0xd0);if(value>3)return false;
    std::string why;return write_native_configuration(c,native_global_configuration(),{{"GameSetup.RulesCoop.Difficulty",int64_t(value)}},"GameSetup",why);
}
inline void forget(uint32_t gui){entries.erase(gui);}
}
