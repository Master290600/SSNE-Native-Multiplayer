// UI thread. Only the server snapshot decides whether a player can shop.
namespace survival_store {
using namespace port::coop::shop;
struct Panel {
    View view;
    std::array<bool,12> owned{};
    bool open=false, mouse=false;
    float x=0,y=0;
    int selected=0, ordered=-1;
    bool dual=false;
    unsigned pending=0;
    uint64_t sent=0,feedback=0;
};
Panel ui;
void clear(){ui={};}
constexpr port::hud_icons::Sprite powers[]={{397,266,35,31},{372,414,31,35},{65,427,32,33}};
void icon(ImDrawList& d,ImVec2 center,float s,const Item& item,bool disabled){
    const auto cell=item.kind==Kind::Power?powers[item.slot]:port::hud_icons::weapons[item.slot];
    port::hud_icons::draw(d,center,{79.f*s,34.f*s},cell,
                          disabled?IM_COL32(140,140,140,136):IM_COL32_WHITE);
}
struct RoundScreen {
    bool defeat=false, eliminated=false;
    unsigned wave=0,seconds=0,kills=0,remaining=0;
};
RoundScreen result;
void sync(){
    result={};
    View v{};
    // The local look hook expires after 200 ms without a frame. A slow
    // frame must not dismiss a shop while the server still permits buying.
    const bool active=g_qol_input_allowed.load() || (ui.open && g_roster_allowed && !g_coop_spectating);
    // A spectator has no input and can have no surviving camera target.
    // Read the host's round state even when the shop is disabled.
    if(active || g_coop_spectating || g_roster_allowed){
        auto read=[&](const port::coop::WorldState& w,port::coop::PlayerId own){
            if(own.slot>=w.players.size() || w.players[own.slot].id!=own)return;
            if(active && !g_weapon_wheel_view.open && !g_weapon_wheel_mouse.owns())v=view(w,own);
            if(v.round && ui.open){
                ui.owned={};ui.dual=false;
                for(const auto& [id,entity]:w.entities){
                    if(entity.kind!=port::coop::EntityKind::Player || entity.owner!=own)continue;
                    const auto it=entity.properties.find("weapon_owned_counts");
                    if(it!=entity.properties.end())if(auto counts=std::get_if<std::vector<int64_t>>(&it->second))
                        for(size_t i=0;i<std::min(ui.owned.size(),counts->size());++i)ui.owned[i]=(*counts)[i]>0;
                    const auto activeCounts=entity.properties.find("weapon_active_counts");
                    if(activeCounts!=entity.properties.end())
                        if(auto counts=std::get_if<std::vector<int64_t>>(&activeCounts->second))
                            ui.dual=counts->size()>1 && (*counts)[1]==2;
                    break;
                }
            }
            auto field=[&](const char* name)->unsigned{
                auto it=w.mission.find(name);
                if(it!=w.mission.end())if(auto value=std::get_if<int64_t>(&it->second))return unsigned(*value);
                return 0;
            };
            using Phase=port::coop::SurvivalPhase;
            if(!field("Session.Survival.Active"))return;
            const auto phase=field("Session.Survival.Phase");
            result.defeat=phase==unsigned(Phase::Defeat);
            result.eliminated=phase==unsigned(Phase::Running) && w.players[own.slot].spectator &&
                              (field("Session.Survival.EliminatedMask")&(1u<<own.slot));
            if(result.defeat){
                result.wave=field("Session.Survival.Wave");
                result.seconds=field("Session.Survival.TimeMS")/1000;
                result.kills=field("Session.Survival.Kills");
                result.remaining=(field("Session.Survival.RemainingMS")+999)/1000;
            }
        };
        std::lock_guard lock(g_session_mutex);
        if(g_coop_host && g_coop_server){
            if(auto w=g_coop_server->latest_world())read(*w,g_coop_server->status().player);
        }else if(g_coop_client && g_coop_peer){
            if(auto w=g_coop_peer->latest_world())read(*w,g_coop_peer->status().player);
        }
    }
    if(!v.round || v.epoch!=ui.view.epoch || v.round!=ui.view.round)ui={};
    if(ui.pending && v.serial>=ui.pending){ui.pending=0;ui.feedback=SDL_GetTicks64()+1800;}
    if(ui.pending && SDL_GetTicks64()-ui.sent>3000)ui.pending=0;
    ui.view=v;
}
void purchase(){
    if(!ui.view.round || ui.pending || ui.selected<0 || unsigned(ui.selected)>=std::size(items))return;
    const auto& item=items[ui.selected];
    if(item.kind==Kind::Power && !ui.view.powerups)return;
    if(item.kind==Kind::Ammo && !ui.owned[item.slot])return;
    // An owned weapon's row and its refill button both use the lower price.
    const int product=ui.selected<ammo_count && ui.owned[item.slot]?ammo_begin+ui.selected:ui.selected;
    const Order order{{},ui.view.epoch,ui.view.round,ui.view.serial+1,unsigned(product)};
    std::lock_guard lock(g_session_mutex);
    const bool sent=g_coop_host && g_coop_server?g_coop_server->purchase(order):
                    g_coop_client && g_coop_peer && g_coop_peer->purchase(order);
    if(sent){ui.ordered=ui.selected;ui.pending=order.serial;ui.sent=SDL_GetTicks64();}
}
struct Layout {
    float scale,left,top;
    ImVec2 p(float x,float y)const{return {left+scale*x,top+scale*y};}
};
Layout layout(){
    const auto& r=g_pointer_image;
    const auto s=std::min(r.width/900.f,r.height/680.f);
    return {s,r.x+r.width*.5f-408*s,r.y+r.height*.5f-301*s};
}
// Keep order IDs independent of the visible row and column.
struct Cell {float x,end,y,h;};
Cell cell(int id){
    if(id>=ammo_begin)return {347,447,122.f+39*(id-ammo_begin+1),35};
    if(id==colt_id)return {20,447,122,35};
    if(id>=weapon_count)return {462,796,122.f+48*(id-weapon_count),44};
    return {20,id<ammo_count?342.f:447.f,122.f+39*(id+1),35};
}
int hit(){
    auto l=layout();
    if(l.scale<=0)return -1;
    const float x=(ui.x-l.left)/l.scale,y=(ui.y-l.top)/l.scale;
    if(x>=754 && x<=802 && y>=12 && y<=60)return -2;
    for(int id=0;id<int(items.size());++id){
        const auto box=cell(id);
        if(items[id].kind==Kind::Power && !ui.view.powerups)continue;
        if(x>=box.x && x<=box.end && y>=box.y && y<=box.y+box.h)return id;
    }
    return -1;
}
bool event(const SDL_Event& e){
    if(!ui.view.round)return false;
    if(e.type==SDL_WINDOWEVENT && (e.window.event==SDL_WINDOWEVENT_FOCUS_LOST || e.window.event==SDL_WINDOWEVENT_MINIMIZED)){
        ui.open=false;return false;
    }
    if(e.type==SDL_KEYUP || e.type==SDL_MOUSEBUTTONUP)return false; // release suppression masks
    const bool toggle=port::multiplayer_event_slots(g_set,port::MP_SHOP,e,true);
    if(!ui.open && !toggle)return false;
    if(e.type==SDL_KEYDOWN && (e.key.keysym.scancode==SDL_SCANCODE_F12 || e.key.keysym.scancode==SDL_SCANCODE_PRINTSCREEN)){
        if(e.key.keysym.scancode==SDL_SCANCODE_F12)ui.open=false;
        return false;
    }
    if(e.type==SDL_KEYDOWN && unsigned(e.key.keysym.scancode)<SDL_NUM_SCANCODES)
        g_chat_key_suppressed[e.key.keysym.scancode]=true;
    if(e.type==SDL_MOUSEBUTTONDOWN)g_chat_mouse_suppressed|=SDL_BUTTON(e.button.button);
    if(toggle){
        ui.open=!ui.open;ui.mouse=false;
        auto l=layout();const auto center=l.p(408,300);ui.x=center.x;ui.y=center.y;
        ui.selected=colt_id;
        cancel_keyboard_jump();g_mouse_dx=g_mouse_dy=0;g_coop_yaw=g_coop_pitch=0;
        return true;
    }
    if(e.type==SDL_MOUSEMOTION){
        const auto& r=g_pointer_image;
        ui.x=std::clamp(g_mouse_captured?ui.x+e.motion.xrel:float(e.motion.x),r.x,r.x+r.width);
        ui.y=std::clamp(g_mouse_captured?ui.y+e.motion.yrel:float(e.motion.y),r.y,r.y+r.height);
        ui.mouse=true;
        if(hit()>=0)ui.selected=hit();
        return true;
    }
    if(e.type==SDL_MOUSEBUTTONDOWN){
        if(e.button.button==SDL_BUTTON_RIGHT || hit()==-2)ui.open=false;
        else if(e.button.button==SDL_BUTTON_LEFT && hit()>=0){ui.selected=hit();purchase();}
        return true;
    }
    if(e.type==SDL_KEYDOWN){
        const bool ammo=ui.selected>=ammo_begin,power=items[ui.selected].kind==Kind::Power;
        const int row=ammo?ui.selected-ammo_begin:power?ui.selected-weapon_count:ui.selected==colt_id?-1:ui.selected;
        ui.mouse=false;
        switch(e.key.keysym.scancode){
        case SDL_SCANCODE_ESCAPE:ui.open=false;break;
        case SDL_SCANCODE_UP:case SDL_SCANCODE_DOWN:{
            const int step=e.key.keysym.scancode==SDL_SCANCODE_UP?-1:1;
            if(ammo)ui.selected=ammo_begin+(row+step+ammo_count)%ammo_count;
            else if(power)ui.selected=weapon_count+(row+step+power_count)%power_count;
            else{
                const int next=(row+1+step+weapon_count+1)%(weapon_count+1);
                ui.selected=next?next-1:colt_id;
            }
            break;
        }
        case SDL_SCANCODE_RIGHT:
            if(!ammo && !power && row>=0 && row<ammo_count)ui.selected=ammo_begin+row;
            else if(!power && ui.view.powerups)ui.selected=weapon_count+std::max(0,row)%power_count;
            break;
        case SDL_SCANCODE_LEFT:
            if(ammo)ui.selected=row;
            else if(power)ui.selected=ammo_begin+row;
            break;
        case SDL_SCANCODE_RETURN:case SDL_SCANCODE_KP_ENTER:if(!e.key.repeat)purchase();break;
        default:break;
        }
        return true;
    }
    return e.type==SDL_MOUSEWHEEL || e.type==SDL_TEXTINPUT;
}
void draw(){
    const auto& r=g_pointer_image;
    if((!ui.view.round && !result.defeat && !result.eliminated) || !r.valid() || port::menu_open() ||
       ssne::local_pause_menu_open() || port::coop::native_frontend_visible() || ssne::native_results_presenting())return;
    if(g_chat.active() && !result.defeat)return;
    auto& d=*ImGui::GetForegroundDrawList();
    const auto l=layout();const float s=l.scale;
    const unsigned lang=std::min(2u,g_set.game_language>=0?unsigned(g_set.game_language):port::native_crosshair_language());
    auto tr=[&](const char* en,const char* de,const char* fr){return qol_text(lang,en,de,fr);};
    constexpr ImU32 gold=IM_COL32(255,230,41,255),white=IM_COL32(251,249,255,255),
        dim=IM_COL32(172,162,210,255),violet=IM_COL32(153,108,235,255),dark=IM_COL32(14,9,46,242);
    auto label=[&](ImVec2 pos,std::string str,float h,ImU32 col,float maxwidth,float align=0.f,bool bold=false){
        auto* f=ImGui::GetFont();float size=h*s;
        auto w=f->CalcTextSizeA(size,9999,0,str.c_str()).x;
        if(w>maxwidth*s){size*=maxwidth*s/w;w=maxwidth*s;}
        pos.x-=w*align;pos.y-=size*.5f;
        auto ink=[&](float x,float y,ImU32 c){d.AddText(f,size,{pos.x+x*s,pos.y+y*s},c,str.c_str());};
        ink(1,2,IM_COL32_BLACK);
        if(bold){
            for(int x=-2;x<=2;++x)for(int y=-2;y<=2;++y)if(x*x+y*y<=5)ink(float(x),float(y)+1,IM_COL32(174,10,6,255));
            ink(1,0,col);
        }
        ink(0,0,col);
    };
    auto p=[&](float x,float y){return l.p(x,y);};
    if(result.eliminated){
        d.AddRectFilled(p(203,522),p(613,565),dark,8*s);
        d.AddRect(p(203,522),p(613,565),violet,8*s);
        label(p(408,543),tr("ELIMINATED  /  SPECTATING","AUSGESCHIEDEN  /  ZUSCHAUER","ELIMINE  /  SPECTATEUR"),22,gold,378,.5f,true);
        return;
    }
    if(result.defeat){
        const auto corner=ImVec2{r.x+r.width,r.y+r.height};
        d.AddRectFilled({r.x,r.y},corner,IM_COL32(6,4,22,255));
        const auto glow=IM_COL32(52,26,113,255),edge=IM_COL32(5,3,23,255);
        d.AddRectFilledMultiColor({r.x,r.y},{corner.x,p(0,301).y},edge,edge,glow,glow);
        d.AddRectFilledMultiColor({r.x,p(0,301).y},corner,glow,glow,edge,edge);
        for(float y=r.y;y<corner.y;y+=std::max(2.f,4*s))
            d.AddLine({r.x,y},{corner.x,y},IM_COL32(4,1,29,60),s);
        for(int i=0;i<3;++i)d.AddCircle(p(408,118),(51+6*i)*s,IM_COL32(151,116,249,130-i*32),96,2*s);
        // Skull badge.
        auto bone=IM_COL32(250,220,154,255),shadow=IM_COL32(25,9,38,255);
        d.AddCircleFilled(p(408,118),48*s,shadow,64);
        d.AddCircleFilled(p(408,111),32*s,bone,48);
        d.AddRectFilled(p(389,117),p(427,150),bone,6*s);
        for(float x:{396.f,420.f})d.AddCircleFilled(p(x,114),9*s,shadow,24);
        d.AddTriangleFilled(p(408,122),p(403,132),p(413,132),shadow);
        for(float x:{398.f,408.f,418.f})d.AddLine(p(x,139),p(x,151),shadow,3*s);
        label(p(408,212),tr("GAME OVER","RUNDE BEENDET","FIN DE MANCHE"),62,gold,680,.5f,true);
        d.AddRectFilled(p(102,276),p(714,401),dark,12*s);
        d.AddRect(p(102,276),p(714,401),violet,12*s,0,2*s);
        auto stat=[&](float x,const char* name,std::string value){
            label(p(x,308),name,19,dim,182,.5f);
            label(p(x,359),value,44,gold,178,.5f,true);
        };
        stat(204,tr("WAVE","WELLE","VAGUE"),std::to_string(result.wave));
        stat(408,tr("TIME","ZEIT","TEMPS"),std::to_string(result.seconds/60)+":"+(result.seconds%60<10?"0":"")+std::to_string(result.seconds%60));
        stat(612,tr("ENEMIES DOWN","TEAM-ABSCH\303\234SSE","ENNEMIS VAINCUS"),std::to_string(result.kills));
        for(float x:{306.f,510.f})d.AddLine(p(x,298),p(x,379),violet,s);
        label(p(408,468),std::string(tr("Next round in ","Neue Runde in ","Prochaine manche dans "))+std::to_string(result.remaining)+" s",27,white,650,.5f);
        return;
    }
    const auto keyname=port::multiplayer_binding_label(g_set,port::MP_SHOP);
    if(!ui.open){
        const float x=r.x+r.width*.5f,y=r.y+r.height-26*s;
        d.AddRectFilled({x-124*s,y-15*s},{x+124*s,y+15*s},dark,7*s);
        d.AddRect({x-124*s,y-15*s},{x+124*s,y+15*s},violet,7*s);
        label({x,y},"["+keyname+"] "+tr("SHOP","SHOP","BOUTIQUE")+"   "+std::to_string(ui.view.credits)+" CR",19,gold,224,.5f);
        return;
    }
    d.AddRectFilled({r.x,r.y},{r.x+r.width,r.y+r.height},IM_COL32(2,0,18,119));
    d.AddRectFilled(p(-5,-5),p(821,607),IM_COL32(2,1,16,215),17*s);
    d.AddRectFilled(p(0,0),p(816,602),dark,13*s);
    for(int y=8;y<595;y+=4)d.AddLine(p(4,y),p(812,y),IM_COL32(96,65,194,30),s);
    d.AddRect(p(0,0),p(816,602),violet,13*s,0,2*s);
    d.AddRect(p(4,4),p(812,598),IM_COL32(84,58,162,245),10*s);
    // Cartoon fuse and brass cap.
    d.AddBezierCubic(p(54,24),p(55,8),p(74,25),p(73,11),gold,3*s);
    d.AddRectFilled(p(45,19),p(58,29),IM_COL32(207,137,45,255),2*s);
    d.AddCircleFilled(p(45,43),21*s,IM_COL32_BLACK);
    d.AddCircleFilled(p(38,34),5*s,white);
    d.AddCircleFilled(p(73,12),4*s,IM_COL32(255,101,21,255));
    label(p(88,39),tr("SURVIVAL SHOP","SURVIVAL-SHOP","BOUTIQUE SURVIE"),38,gold,381,0,true);
    label(p(511,39),"CREDITS",19,dim,98);
    const auto money=std::to_string(ui.view.credits);
    auto& digits=g_hand_grenade_hud.digits();
    float ds=std::min(1.05f,112.f/std::max(1.f,port::HudDigits::width(money,1.f)))*s;
    if(!digits.draw(d,p(622,39),money,ds))label(p(622,39),money,28,gold,112,0,true);
    label(p(778,37),"X",28,ui.mouse && hit()==-2?gold:white,40,.5f);
    d.AddLine(p(19,76),p(796,76),violet,2*s);
    label(p(26,99),tr("WEAPONS","WAFFEN","ARMES"),23,gold,230,0,true);
    label(p(397,99),tr("AMMO","MUNITION","MUNITIONS"),18,gold,98,.5f,true);
    label(p(468,99),"POWER-UPS",23,gold,228,0,true);
    for(int i=0;i<int(items.size());++i){
        const auto& item=items[i];
        const bool power=item.kind==Kind::Power,ammo=item.kind==Kind::Ammo;
        const auto [x,end,y,h]=cell(i);
        const bool owned=(i<ammo_count && ui.owned[item.slot]) || (i==colt_id && ui.dual);
        const bool disabled=(power&&!ui.view.powerups) || (ammo&&!ui.owned[item.slot]),active=i==ui.selected;
        d.AddRectFilled(p(x,y),p(end,y+h),active?IM_COL32(98,49,148,255):ammo?IM_COL32(49,38,103,236):IM_COL32(40,29,92,235),5*s);
        if(active)d.AddRect(p(x,y),p(end,y+h),gold,5*s,0,2*s);
        if(!ammo){
            icon(d,p(x+(power?25:47),y+h*.5f),s,item,disabled);
            label(p(x+(power?51:94),y+h*.5f),item.names[lang],19,disabled?dim:active?gold:white,power?190:151);
        }
        const auto price=disabled?std::string("--"):owned?tr("Owned","Im Besitz","Acquis"):std::to_string(item.cost)+" CR";
        label(p(ammo?(x+end)*.5f:end-10,y+h*.5f),price,18,
              !disabled && !owned && item.cost<=ui.view.credits?gold:dim,70,ammo?.5f:1.f);
    }
    const auto& selected=items[ui.selected];
    d.AddRectFilled(p(462,284),p(796,549),IM_COL32(25,16,68,240),8*s);
    d.AddRect(p(462,284),p(796,549),violet,8*s);
    label(p(629,318),selected.names[lang],24,gold,304,.5f,true);
    const bool ammo=selected.kind==Kind::Ammo, colt=selected.kind==Kind::Colt;
    const bool refill=ammo || (ui.selected<ammo_count && ui.owned[selected.slot]);
    const bool locked=ammo && !ui.owned[selected.slot];
    const auto cost=refill && !ammo?items[ammo_begin+ui.selected].cost:selected.cost;
    label(p(629,360),colt?tr("Dual Colts","Doppel-Colt","Deux Colts"):selected.slot==11?"+1 Serious Bomb":selected.kind==Kind::Power?std::to_string(selected.amount)+" s":
          "+"+std::to_string(selected.amount)+tr(" ammo"," Munition"," munitions"),23,white,300,.5f);
    if(refill)label(p(629,393),locked?tr("Buy the weapon first","Zuerst Waffe kaufen","Achetez d'abord l'arme"):
          tr("Refill","Nachkaufen","Recharge")+std::string("  ")+std::to_string(cost)+" CR",17,dim,310,.5f);
    d.AddLine(p(485,418),p(773,418),violet);
    label(p(629,438),"+"+std::to_string(kill_reward)+tr(" CR per kill"," CR pro Abschuss"," CR par ennemi"),18,gold,310,.5f);
    label(p(629,461),"+"+std::to_string(wave_reward)+tr(" CR per wave survived"," CR pro geschaffter Welle"," CR par vague termin\303\251e"),18,gold,310,.5f);
    label(p(629,487),ui.view.powerups?tr("No pause during shopping","Spiel l\303\244uft weiter","Partie en cours"):
          tr("Power-ups disabled","Power-ups aus","Power-ups inactifs"),17,dim,304,.5f);
    const bool receipt=ui.selected==ui.ordered && SDL_GetTicks64()<ui.feedback;
    const char* status=ui.pending?"...":
        receipt&&ui.view.result==Bought?tr("Purchased!","Gekauft!","Achet\303\251 !"):
        receipt&&ui.view.result==Full?tr("Full or active","Voll oder aktiv","Plein ou actif"):
        receipt&&ui.view.result==Unavailable?tr("Unavailable","Nicht verf\303\274gbar","Indisponible"):
        colt && ui.dual?tr("Already owned","Bereits im Besitz","Acquis"):
        locked?tr("Not owned","Nicht im Besitz","Non acquis"):
        cost>ui.view.credits?tr("Need more credits","Zu wenig Credits","Cr\303\251dits insuffisants"):
        tr("Ready to buy","Kauf m\303\266glich","Achat possible");
    label(p(629,516),status,20,white,300,.5f);
    label(p(408,574),tr("Click / Enter   Buy       Esc   Close","Klick / Enter   Kaufen       Esc   Schlie\303\237en",
          "Clic / Entr\303\251e   Acheter       Esc   Fermer"),18,white,760,.5f);
    if(ui.mouse){
        d.AddCircle({ui.x,ui.y},10*s,IM_COL32(137,72,255,206),24,5*s);
        d.AddCircle({ui.x,ui.y},10*s,white,24,1.5f*s);
    }
}
}
