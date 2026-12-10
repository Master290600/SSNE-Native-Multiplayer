// Direct PC implementation of the PAL CPU skinning kernel (8012F968).
// The animator, host poses, mesh ownership, cache publication and renderer stay
// on their existing paths. Arithmetic follows decompiled/animation_skin.cpp;
// do not reassociate its single-precision rounding boundaries.
namespace native_skinning {
constexpr uint32_t address=0x8012F968u;
PPCFunc original=nullptr;
using Vec=std::array<float,3>;
using Matrix=std::array<float,12>;
struct Range {uint32_t begin=0,bytes=0;};
bool ram(uint32_t p,uint64_t bytes) {
    return p>=0x80000000u && !(p&3u) && bytes<=guest_ram_size() && uint64_t(p)+bytes<=guest_ram_end();
}
bool overlap(Range a,Range b) {return a.bytes && b.bytes && uint64_t(a.begin)<uint64_t(b.begin)+b.bytes && uint64_t(b.begin)<uint64_t(a.begin)+a.bytes;}
Range cleared(uint32_t p,uint32_t bytes){return {p&~31u,bytes?uint32_t((uint64_t(bytes)+(p&31u)+31u)&~31ull):0};}
float read(uint32_t p){return u2f(mem_read32(p));}
void write(uint32_t p,float v){mem_write32(p,f2u(v));}
Vec vector(uint32_t p){return {read(p),read(p+4),read(p+8)};}
void vector(uint32_t p,const Vec& v){for(unsigned k=0;k<3;++k)write(p+k*4,v[k]);}
float mul(float a,float b){return float(double(a)*b);}
float madd(float a,float b,float c){return float(double(a)*b+c);}
float add(float a,float b){return float(double(a)+b);}
void poll(PPCContext& ctx){SSNE_POLL();}

bool is_hd_colt_hands(const PPCContext& c) {
    if (!ram(c.r[3], 16)) return false;
    const auto model = mem_read32(c.r[3] + 12);
    if (!ram(model, 0x34)) return false;
    const auto positions = mem_read32(model + 0x1C);
    const auto normals = mem_read32(model + 0x20);
    if (!ram(positions, 16) || !ram(normals, 16) ||
        mem_read32(positions + 12) != 12 || mem_read32(normals + 12) != 12) return false;

    // The verified PAL Data/Hands archives preserve the Desert Hawk skeleton.
    // Match the source array layouts of both shipped HD-hand revisions, including
    // the extended reload arm. The stock and HD-weapons-only layouts differ.
    const auto vertex_count = mem_read32(positions + 8);
    if (vertex_count != 4980 && vertex_count != 9332 &&
        vertex_count != 9474 && vertex_count != 13826) return false;
    if (mem_read32(normals + 8) != vertex_count + 402 ||
        mem_read32(positions + 4) != vertex_count * 12 ||
        mem_read32(normals + 4) != (vertex_count + 402) * 12) return false;

    const auto first_bone = mem_read32(model + 0x30);
    if (!ram(first_bone, 8)) return false;
    const auto name = mem_read32(first_bone + 4);
    constexpr char first_bone_name[] = "L_gun_ammo";
    if (name < 0x80000000u || uint64_t(name) + sizeof(first_bone_name) > guest_ram_end()) return false;
    for (unsigned i = 0; i < sizeof(first_bone_name); ++i)
        if (mem_read8(name + i) != first_bone_name[i]) return false;
    return true;
}

bool has_hd_shotgun_shells(uint32_t model) {
    const auto positions=mem_read32(model+0x1C);
    if (!ram(positions,16)) return false;
    const auto count=mem_read32(positions+8);
    if (count!=5377 && count!=4446) return false; // HD arsenal and weapons-only layouts
    const auto named_bone=[](uint32_t bone,const char* name,size_t bytes) {
        if (!ram(bone,0x34)) return false;
        const auto address=mem_read32(bone+4);
        return address>=0x80000000u && uint64_t(address)+bytes<=guest_ram_end() &&
            std::memcmp(host_ptr(address),name,bytes)==0;
    };
    auto bone=mem_read32(model+0x30);
    for (const char* name : {"Cartridge_02", "Cartridge_01"}) {
        if (!named_bone(bone,name,sizeof("Cartridge_01")) || mem_read32(bone+12)!=136) return false;
        bone=mem_read32(bone);
    }
    for(unsigned i=2;i<13;++i) {
        if (!ram(bone,0x34)) return false;
        bone=mem_read32(bone);
    }
    return named_bone(bone,"Barrel",sizeof("Barrel")) && mem_read32(bone+8)==13;
}

bool skin_index_range(uint32_t address,unsigned count,uint32_t output_bytes) {
    if(!count)return true;
    if(output_bytes<12)return false;
    const auto maximum=(output_bytes-12)/12;
    // The full index array has already been checked as ordinary guest RAM.
    // Scan it contiguously, without repeating address-space checks per index.
    const auto* indices=host_ptr(address);
    unsigned outside=0;
    for(unsigned i=0;i<count;++i){
        uint32_t word;
        std::memcpy(&word,indices+i*4,sizeof(word));
        outside|=SSNE_BSWAP32(word)>maximum;
    }
    return outside==0;
}

// Validate before the first write. Exotic overlapping buffers, non-F32 GQRs,
// zero-count groups and out-of-range indices retain the translated path.
bool supported(PPCContext& c) {
    if(c.gqr[0]!=0 || !ram(c.r[13]-0x4464,8) || read(c.r[13]-0x4464)!=.5f || read(c.r[13]-0x4460)!=3.f ||
       !ram(c.r[3],16) || !ram(c.r[4],8) || (c.r[5] && !ram(c.r[5],8)))return false;
    const auto data=mem_read32(c.r[3]+12);
    if(!ram(data,0x34))return false;
    const auto pos=mem_read32(c.r[4]),pbytes=mem_read32(c.r[4]+4);
    const auto norm=c.r[5]?mem_read32(c.r[5]):0,nbytes=c.r[5]?mem_read32(c.r[5]+4):0;
    if(pbytes>4*1024*1024 || nbytes>4*1024*1024 || !ram(pos,pbytes) || (c.r[5] && !ram(norm,nbytes)))return false;
    const auto scratch=mem_read32(0x802ABAD4u);
    static const bool scan_indices=[] {
        const auto* mode=std::getenv("SSNE_NATIVE_SKIN_PREFLIGHT");
        return !mode || std::strcmp(mode,"0")!=0;
    }();
    uint32_t max_count=0,groups=0;
    for(auto bone=mem_read32(data+0x30);bone;bone=mem_read32(bone)) {
        if(++groups>256 || !ram(bone,0x34))return false;
        const auto n=mem_read32(bone+12),nn=c.r[5]?mem_read32(bone+40):0;
        if(!n || n>8192 || nn>8192)return false;
        max_count=std::max(max_count,std::max(n,nn));
        const auto indices=mem_read32(bone+20),normal_indices=nn?mem_read32(bone+48):0;
        if(!ram(mem_read32(bone+16),uint64_t(n)*12) || !ram(indices,uint64_t(n)*4) || !ram(mem_read32(bone+24),uint64_t(n)*4))return false;
        if(nn && (!ram(mem_read32(bone+44),uint64_t(nn)*12) || !ram(normal_indices,uint64_t(nn)*4)))return false;
        if(scan_indices){
            if(!skin_index_range(indices,n,pbytes) || !skin_index_range(normal_indices,nn,nbytes))return false;
        }else{
            for(unsigned i=0;i<n;++i)if(uint64_t(mem_read32(mem_read32(bone+20)+i*4))*12+12>pbytes)return false;
            for(unsigned i=0;i<nn;++i)if(uint64_t(mem_read32(mem_read32(bone+48)+i*4))*12+12>nbytes)return false;
        }
    }
    if(!ram(c.r[6],uint64_t(groups)*48) || (max_count && !ram(scratch,uint64_t(max_count)*12)))return false;
    const std::array<Range,3> outputs={cleared(pos,pbytes),cleared(norm,nbytes),Range{scratch,max_count*12}};
    for(unsigned i=0;i<3;++i){if(outputs[i].bytes && !ram(outputs[i].begin,outputs[i].bytes))return false;for(unsigned j=0;j<i;++j)if(overlap(outputs[i],outputs[j]))return false;}
    auto disjoint=[&](uint32_t p,uint32_t n){for(auto out:outputs)if(overlap(out,{p,n}))return false;return true;};
    if(!disjoint(c.r[3],16) || !disjoint(data,0x34) || !disjoint(c.r[4],8) || (c.r[5] && !disjoint(c.r[5],8)) || !disjoint(c.r[6],groups*48) || !disjoint(0x802ABAD4,4))return false;
    for(auto bone=mem_read32(data+0x30);bone;bone=mem_read32(bone)) {
        const auto n=mem_read32(bone+12),nn=c.r[5]?mem_read32(bone+40):0;
        if(!disjoint(bone,0x34) || !disjoint(mem_read32(bone+16),n*12) || !disjoint(mem_read32(bone+20),n*4) || !disjoint(mem_read32(bone+24),n*4) ||
           (nn && (!disjoint(mem_read32(bone+44),nn*12) || !disjoint(mem_read32(bone+48),nn*4))))return false;
    }
    return true;
}
Vec point(const Matrix& m,const Vec& v,bool single,bool fast) {
    Vec out;
    for(unsigned row=0;row<3;++row){const auto k=row*4;
        if(!single && (row<2 || fast))out[row]=madd(m[k+2],v[2],madd(m[k+1],v[1],madd(m[k],v[0],m[k+3])));
        else out[row]=add(madd(m[k+2],v[2],mul(m[k],v[0])),madd(m[k+3],1.f,mul(m[k+1],v[1])));
    }return out;
}
Vec normal(const Matrix& m,const Vec& v,bool single) {
    if(single){Vec out;for(unsigned row=0;row<3;++row){const auto k=row*4;out[row]=madd(m[k+2],v[2],add(mul(m[k],v[0]),mul(m[k+1],v[1])));}return out;}
    return {madd(m[2],v[2],madd(m[1],v[1],mul(m[0],v[0]))),madd(m[6],v[2],madd(m[5],v[1],mul(m[4],v[0]))),add(madd(m[10],v[2],mul(m[8],v[0])),mul(m[9],v[1]))};
}
Matrix skin_matrix(uint32_t address) {
    Matrix matrix;
    for (unsigned i=0;i<12;++i) matrix[i]=read(address+i*4);
    return matrix;
}

float dot(const Vec& a,const Vec& b) {
    return a[0]*b[0]+a[1]*b[1]+a[2]*b[2];
}
Vec cross(const Vec& a,const Vec& b) {
    return {a[1]*b[2]-a[2]*b[1],a[2]*b[0]-a[0]*b[2],a[0]*b[1]-a[1]*b[0]};
}
Vec unit(Vec v) {
    const auto length=std::sqrt(dot(v,v));
    if (length>0.f) for(auto& component:v) component/=length;
    return v;
}
Vec column(const Matrix& matrix,unsigned i) {
    return {matrix[i],matrix[i+4],matrix[i+8]};
}
float smooth_fraction(float start,float end,float value) {
    const auto fraction=std::clamp((value-start)/(end-start),0.f,1.f);
    return fraction*fraction*(3.f-2.f*fraction);
}

Matrix fit_shell_to_chamber(const Matrix& shell,const Matrix& barrel,unsigned side) {
    // Measured on the two HD shells and the openings in the HD barrel mesh.
    constexpr Vec rims[]={{-.08456f,-.68902f,1.13318f},{.05275f,-.68949f,1.13155f}};
    constexpr Vec mouths[]={{.24747f,-.88417f,1.11048f},{.28818f,-.88417f,1.11048f}};
    const auto rim=point(shell,rims[side],false,false);
    const auto mouth=point(barrel,mouths[side],false,false);
    const auto forward=unit(column(barrel,2)),right=unit(column(barrel,0));
    const auto up=cross(forward,right);
    const Vec delta={rim[0]-mouth[0],rim[1]-mouth[1],rim[2]-mouth[2]};
    const auto depth=dot(delta,forward);
    const auto x=dot(delta,right),y=dot(delta,up);
    const auto distance=std::sqrt(x*x+y*y);
    const auto near=smooth_fraction(-.155f,-.125f,depth)*(1.f-smooth_fraction(.055f,.075f,distance));
    if (near==0.f) return shell;

    // Straighten and center behind the breech, then slide the cylindrical
    // body in. The wider brass rim stops just outside the opening.
    constexpr float rim_clearance=-.0018f;
    // Once inserted, the original shell track drifts sideways as the breech
    // closes. Keep the rim seated in barrel space through that part of the clip.
    const auto settled=smooth_fraction(-.022f,-.016f,depth)*
        (1.f-smooth_fraction(.019f,.024f,distance));
    const auto aligned=std::lerp(near*(1.f-smooth_fraction(.024f,.055f,distance)),1.f,settled);
    const auto insertion=1.f-smooth_fraction(.012f,.024f,distance);
    const auto approach=std::min(depth,-.112f);
    const auto inserted=std::min(depth+.011f,rim_clearance);
    const auto travel=std::lerp(
        std::lerp(depth,std::lerp(approach,inserted,insertion),near),rim_clearance,settled);
    Vec axis=column(shell,2),horizontal=column(shell,0);
    for(unsigned i=0;i<3;++i) {
        axis[i]=std::lerp(axis[i],forward[i],aligned);
        horizontal[i]=std::lerp(horizontal[i],right[i],settled);
    }
    axis=unit(axis);
    const auto projection=dot(horizontal,axis);
    for(unsigned i=0;i<3;++i) horizontal[i]-=projection*axis[i];
    horizontal=unit(horizontal);
    const auto vertical=cross(axis,horizontal);

    Matrix fitted{};
    for(unsigned i=0;i<3;++i){
        const auto row=i*4;
        fitted[row]=horizontal[i];fitted[row+1]=vertical[i];fitted[row+2]=axis[i];
        fitted[row+3]=mouth[i]+right[i]*(x*(1.f-aligned))+up[i]*(y*(1.f-aligned))+forward[i]*travel
            -dot({horizontal[i],vertical[i],axis[i]},rims[side]);
    }
    return fitted;
}

void transform(PPCContext& c,const Matrix& m,uint32_t input,uint32_t output,uint32_t count,bool normals) {
    const bool fast=!normals && count>15;const uint32_t step=fast?2:1,groups=(count+step-1)/step;
    std::array<Vec,2> current{},next{};
    auto calculate=[&](unsigned base,auto& target){for(unsigned k=0;k<step && base+k<count;++k){auto v=vector(input+(base+k)*12);target[k]=normals?normal(m,v,count==1):point(m,v,count==1,fast);}};
    calculate(0,current);
    for(unsigned g=0;g<groups;++g){
        if(g+1<groups)calculate((g+1)*step,next);
        for(unsigned k=0;k<step && g*step+k<count;++k)vector(output+(g*step+k)*12,current[k]);
        if(g+2<groups)poll(c);current=next;
    }
}
void normalize(Vec& v) {
    const float squared=add(madd(v[2],v[2],mul(v[0],v[0])),mul(v[1],v[1]));
    const double estimate=1.0/std::sqrt(double(squared));
    const float estimate_squared=float(estimate*estimate),half=float(estimate*.5);
    const float inverse=mul(float(-(double(estimate_squared)*squared-3.0)),half);
    for(auto& f:v)f=mul(f,inverse);
}
void kernel(PPCContext& c) {
    // Preserve original cache-line clearing and its interrupt safe points.
    // No persistent decoded pointers or geometry cache can outlive resources.
    const auto resource=c.r[3],pd=c.r[4],nd=c.r[5],matrices=c.r[6];
    const auto pos=mem_read32(pd),norm=nd?mem_read32(nd):0;
    auto clear=[&](uint32_t p,uint32_t bytes){auto call=c;call.r[3]=p;call.r[4]=bytes;ssne_call(call,0x801B54C8);};
    clear(pos,mem_read32(pd+4));if(nd)clear(norm,mem_read32(nd+4));
    const auto scratch=mem_read32(0x802ABAD4u);auto matrix=matrices;
    const auto model=mem_read32(resource+12);
    unsigned shells_left=has_hd_shotgun_shells(model)?2u:0u;
    // The verified HD shotgun skeleton has both cartridges first and Barrel at index 13.
    const auto barrel=shells_left?skin_matrix(matrices+13*48):Matrix{};
    for(auto bone=mem_read32(model+0x30);bone;matrix+=48){
        const auto count=mem_read32(bone+12),indices=mem_read32(bone+20),weights=mem_read32(bone+24);
        auto transform_matrix=skin_matrix(matrix);
        const bool fit_shell=shells_left!=0;
        if(fit_shell) transform_matrix=fit_shell_to_chamber(transform_matrix,barrel,2-shells_left--);
        transform(c,transform_matrix,mem_read32(bone+16),scratch,count,false);
        for(unsigned i=0;i<count;++i){
            const auto target=pos+mem_read32(indices+i*4)*12;const auto in=vector(scratch+i*12);auto out=vector(target);const auto weight=read(weights+i*4);
            for(unsigned k=0;k<3;++k)out[k]=add(out[k],mul(in[k],weight));vector(target,out);if(i+1<count)poll(c);
        }
        const auto n=nd?mem_read32(bone+40):0;
        if(n){const auto ni=mem_read32(bone+48);transform(c,fit_shell?transform_matrix:skin_matrix(matrix),mem_read32(bone+44),scratch,n,true);
            for(unsigned i=0;i<n;++i){auto out=vector(scratch+i*12);normalize(out);vector(norm+mem_read32(ni+i*4)*12,out);if(i+1<n)poll(c);}
        }
        bone=mem_read32(bone);if(bone)poll(c);
    }
    c.r[3]=0;
}
void hook(PPCContext& c){
    perf::Scope timer("cpu_skinning");
    // This setting is for reproducible developer A/B runs, not a save option.
    static const bool enabled=[] {auto v=std::getenv("SSNE_NATIVE_SKINNING");return !v || std::strcmp(v,"0");}();
    poll(c);
    if (is_hd_colt_hands(c)) {
        // Queued indexed draws can still read the previous hand pose. Drain
        // them before either skinning implementation clears or reuses its arrays.
        gx_sync();
        static const bool trace = std::getenv("SSNE_TEST_HIDDEN") && std::getenv("SSNE_TEST_COLT_SKIN_FENCE_TRACE");
        static unsigned samples = 0;
        if (trace && samples++ < 8) log_message("[hd-colt-hands] fenced queued GX reads before skinning");
    }
    if(!enabled || !supported(c)){ssne_call_original(c,address,original);return;}
    kernel(c);
}
void install(){
    const auto* entry=ssne_find_func(address);
    if(mem_read32(0x80000000)!=0x47334250u || !entry)return;
    constexpr std::array<uint32_t,6> signature={0x9421FF50u,0x7C0802A6u,0x7D800026u,0xBE61007Cu,0x900100B4u,0x91810078u};
    for(unsigned i=0;i<signature.size();++i)if(mem_read32(address+i*4)!=signature[i])return;
    original=entry->func;ssne_install_hook(address,hook);
    log_message("[ssne] native PC CPU skinning installed (PAL 8012F968)");
}
}
