// The native emitter list carries a separate first-person plume for each
// owner. Move only that plume's draw origin to the fixed weapon muzzle.
struct MirroredGasMuzzleView {
    struct Puff { uint32_t proxy; float age; };
    uint32_t pilot=0, mask=0;
    std::vector<Puff> puffs;
    bool collected=false;

    static float fade(float value,float beginning,float ending) {
        const float fraction=std::clamp((value-beginning)/(ending-beginning),0.f,1.f);
        return 1.f-fraction*fraction*(3.f-2.f*fraction);
    }

    void collect(uint32_t sda) {
        collected=true;
        if(!held_pistol_readable(sda-0x5F9Cu,8))return;
        const auto count=mem_read32(sda-0x5F98u);
        if(count>4096)return;
        auto node=mem_read32(sda-0x5F9Cu);
        for(unsigned i=0;i<count && held_pistol_readable(node,0x68);++i) {
            const auto next=mem_read32(node+0x60);
            const float age=u2f(mem_read32(node+0x44));
            const auto proxy=mem_read32(node+0x3C);
            if(age>=0.f && mem_read32(node)<=2 &&
               held_pistol_readable(proxy,0x34) && mem_read32(proxy+0x24)==9u &&
               mem_read32(proxy+0x30)==mask) {
                puffs.push_back({proxy,age});
            }
            node=next;
        }
    }

    const Puff* find(const PPCContext& ctx) {
        const auto proxy=ctx.r[3];
        if(!mask || !held_pistol_readable(proxy,0x34) || mem_read32(proxy+0x24)!=9u ||
           mem_read32(proxy+0x30)!=mask)return nullptr;
        if(!collected)collect(ctx.r[13]);
        const auto found=std::find_if(puffs.begin(),puffs.end(),[proxy](const auto& puff){return puff.proxy==proxy;});
        return found==puffs.end()?nullptr:&*found;
    }
};

thread_local MirroredGasMuzzleView* g_mirrored_gas_view=nullptr;

class MirroredGasMuzzleDrawScope {
    uint32_t matrix_=0;
    std::array<uint32_t,3> saved_{};
public:
    explicit MirroredGasMuzzleDrawScope(const PPCContext& ctx) {
        auto* const view=g_mirrored_gas_view;
        const auto proxy=ctx.r[3];
        const bool mirror=g_mirror_world_pass;
        const bool comfort=g_wide_angle_view.strength>0.f;
        if((!mirror && !comfort) || !view || !held_pistol_readable(view->pilot,8))return;
        const auto* puff=view->find(ctx);
        if(!puff)return;

        const auto matrix=mem_read32(proxy+4), pilot_matrix=mem_read32(view->pilot+4);
        if(!held_pistol_readable(matrix,0x30) || !held_pistol_readable(pilot_matrix,0x30))return;
        constexpr auto camera_to_world=0x802921B4u;
        std::array<float,3> right{}, muzzle{}, position{}, difference{};
        float side=0.f, muzzle_depth=0.f, puff_depth=0.f;
        for(unsigned axis=0;axis<3;++axis) {
            const auto offset=16u*axis;
            const auto translation=offset+12u;
            const float eye=u2f(mem_read32(camera_to_world+translation));
            right[axis]=u2f(mem_read32(camera_to_world+offset));
            const float forward=u2f(mem_read32(camera_to_world+offset+8u));
            muzzle[axis]=u2f(mem_read32(pilot_matrix+translation));
            saved_[axis]=mem_read32(matrix+translation);
            position[axis]=u2f(saved_[axis]);
            difference[axis]=position[axis]-muzzle[axis];
            side+=right[axis]*(muzzle[axis]-eye);
            muzzle_depth+=forward*(muzzle[axis]-eye);
            puff_depth+=forward*(position[axis]-eye);
        }
        if(!(muzzle_depth>.2f && muzzle_depth<4.f && std::abs(side)<2.f))return;

        // Apply one lateral offset to every puff. Keep their relative motion
        // in world space so the wake trails the muzzle in either view.
        const float shift=mirror?-2.f*side:0.f;
        const auto distance=std::hypot(difference[0],difference[1],difference[2]);
        const float weight=comfort && puff->age<.18f && puff_depth>.2f && puff_depth<6.f && distance<3.6f
            ? (puff_depth/muzzle_depth)*MirroredGasMuzzleView::fade(puff->age,.025f,.18f)*
                MirroredGasMuzzleView::fade(distance,2.f,3.6f)
            : 0.f;
        if(std::abs(shift)<=.0001f && weight==0.f)return;
        const auto displacement=wide_angle_muzzle_displacement(muzzle,mirror);
        matrix_=matrix;
        // The native proxy uploads a copy of this draw matrix. Its airborne
        // particle position, velocity, age and contact state stay untouched.
        for(unsigned axis=0;axis<3;++axis)
            mem_write32(matrix_+16u*axis+12u,
                        f2u(position[axis]+right[axis]*shift+displacement[axis]*weight));
    }
    ~MirroredGasMuzzleDrawScope() {
        if(matrix_)
            for(unsigned axis=0;axis<3;++axis)
                mem_write32(matrix_+16u*axis+12u,saved_[axis]);
    }
    MirroredGasMuzzleDrawScope(const MirroredGasMuzzleDrawScope&)=delete;
    MirroredGasMuzzleDrawScope& operator=(const MirroredGasMuzzleDrawScope&)=delete;
};
