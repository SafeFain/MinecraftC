#include "core/PlayerSkin.h"
#include <algorithm>
#include <stdexcept>
#include <stb_image.h>

namespace Skins {
namespace {
int offset(int x,int y) { return (y*64+x)*4; }
void mirror(Pixels& p,int src,int dst) {
    for(int s=0;s<6;++s) {
        auto a=face(src,s==SideA?SideB:s==SideB?SideA:s,false,false);
        auto b=face(dst,s,false,false);
        for(int v=0;v<b.h;++v) for(int u=0;u<b.w;++u)
            std::copy_n(&p[offset(a.x+a.w-1-u,a.y+v)],4,&p[offset(b.x+u,b.y+v)]);
    }
}
struct Palette { unsigned hair,skin,jacket,hem,pants,boots; };
constexpr Palette colors[] = {
    {0x4d3025,0xe7ad76,0x267561,0xffbd4b,0x384455,0x482f2c},
    {0x252432,0x995f48,0x345794,0x90e4df,0x202940,0x222334},
    {0x682e28,0xf4c597,0xb94335,0xffde92,0x41474d,0x532e21},
    {0x342335,0xc68866,0x6a509b,0xf2b2e2,0x272e52,0x332439}
};
// The four outfits are drawn in face coordinates, including a separate outer garment.
unsigned paint(int id,int part,int side,bool outer,int x,int y,int w) {
    const auto& c=colors[id];
    const bool front=side==Front, back=side==Back, cap=side>=Top;
    if(part==Head) {
        if(outer) {
            if(id==1 && front && y==4 && x>0 && x<7) return 0x76cdde;
            if(id==3) return cap || !front || y<2 || x==0 || x==7 ? c.jacket:0;
            if(id==1) return 0;
            return side==Top || (!cap && y<2) ? (y==1?c.hem:c.jacket):0;
        }
        if(side==Top || back || y<2 || (!front && !cap && y<5) ||
           (front && y<4 && (x==0 || x==7 || (x==2+id && y==2)))) return c.hair;
        if(front && y==4 && (x==2 || x==5)) return 0x252238;
        if(front && y==4 && (x==1 || x==6)) return 0xfff6e7;
        if(front && y==6 && (x==3 || x==4)) return 0x924838;
        return c.skin;
    }
    if(part==Body) {
        if(outer) {
            if(!cap && y<2) return c.hem;
            if(front && (x==3 || x==4)) return 0;
            if(back && x>=1 && x<=6 && y>=3 && y<10)
                return y==5 || (x==3 && y==6) ? c.hem:c.boots;
            if(front && y==5 && x>4) return c.hem;
            return !cap && y==10 ? c.boots:0;
        }
        if(front && x==3 && y%3==0) return c.hem;
        return y>=10 ? c.pants:c.jacket;
    }
    if(part==LeftArm || part==RightArm) {
        if(outer) {
            if(side==Bottom || y>=10) return 0;
            if(y==9 || (part==LeftArm && y==3)) return c.hem;
            return y<3 || id==3 ? c.jacket:0;
        }
        return side==Bottom || y>=7 ? c.skin:c.jacket;
    }
    if(outer) return !cap && y==8 ? c.hem : (!cap && y>8 ? c.boots:0);
    if(front && y==6 && x<w-1) return c.hair;
    return y>=9 || side==Bottom ? c.boots:c.pants;
}
}

Appearance preset(uint8_t id) {
    if(id>=Custom) throw std::invalid_argument("Unknown outfit");
    return {id,id==1 || id==3,All,{}};
}

Appearance decode(std::span<const uint8_t> png) {
    constexpr uint8_t signature[]={137,80,78,71,13,10,26,10};
    int w=0,h=0,n=0;
    if(png.size()>MaxFile || png.size()<33 || !std::equal(std::begin(signature),std::end(signature),png.begin()) ||
       !stbi_info_from_memory(png.data(),int(png.size()),&w,&h,&n) || w!=64 || (h!=32 && h!=64))
        throw std::invalid_argument("Expected a 64x64 or 64x32 PNG");
    std::unique_ptr<stbi_uc,decltype(&stbi_image_free)> data(
        stbi_load_from_memory(png.data(),int(png.size()),&w,&h,&n,4),stbi_image_free);
    if(!data || w!=64 || (h!=32 && h!=64)) throw std::invalid_argument("Invalid PNG");
    auto p=std::make_shared<Pixels>();
    std::copy_n(data.get(),w*h*4,p->begin());
    if(h==32) {
        mirror(*p,RightArm,LeftArm);
        mirror(*p,RightLeg,LeftLeg);
        // Legacy editors often filled the entire unused hat rectangle with opaque black.
        bool opaque=true;
        for(int y=0;y<16;++y) for(int x=32;x<64;++x)
            opaque &= (*p)[offset(x,y)+3]==255;
        if(opaque) for(int y=0;y<16;++y) std::fill_n(&(*p)[offset(32,y)],128,uint8_t{0});
    }
    bool slim=h==64;
    for(int part:{LeftArm,RightArm}) {
        auto b=layout[part];
        for(int y=4;y<16;++y) for(int x=14;x<16;++x)
            if((*p)[offset(b.x+x,b.y+y)+3]) slim=false;
    }
    return {Custom,slim,All,p};
}

Pixels visible(const Appearance& a) {
    Pixels p{};
    if(a.preset>Custom || (a.preset==Custom && !a.custom)) throw std::invalid_argument("Invalid skin");
    for(int part=0;part<Count;++part) for(int layer=0;layer<2;++layer) {
        if(layer && !(a.layers&(1<<part))) continue;
        for(int s=0;s<6;++s) {
            auto r=face(part,s,layer!=0,a.slim);
            for(int y=0;y<r.h;++y) for(int x=0;x<r.w;++x) {
                auto i=offset(r.x+x,r.y+y);
                if(a.preset==Custom) {
                    if(layer && !(*a.custom)[i+3]) continue;
                    std::copy_n(&(*a.custom)[i],4,&p[i]);
                    if(!layer) p[i+3]=255;
                } else {
                    auto color=paint(a.preset,part,s,layer!=0,x,y,r.w);
                    if(!color) continue;
                    p[i]=uint8_t(color>>16);p[i+1]=uint8_t(color>>8);p[i+2]=uint8_t(color);p[i+3]=255;
                }
            }
        }
    }
    return p;
}
} // namespace Skins
