#include "ui/SkinMenu.h"
#include "ui/UIRenderer.h"
#include "ui/UIStyle.h"
#include "core/Input.h"
#include "core/Utf8.h"
#include "player/SkinGeometry.h"
#include <algorithm>
#include <cmath>
#include <fstream>

namespace {
constexpr size_t pageSize=4;
constexpr const char* labels[]={"hat","coat","left_arm","right_arm","left_leg","right_leg"};
glm::vec4 colorAt(const Skins::Pixels& pixels,int x,int y,float shade) {
    auto p=&pixels[4*(x+y*64)];
    return glm::vec4(glm::vec3(p[0],p[1],p[2])*(shade/255.f),p[3]>=128?1.f:0.f);
}

// Orthographic turntable. Project the same bind-space cuboids as the player rig.
// With yaw only, visible faces of one box meet at vertical edges. Sort the
// disjoint limbs back to front and paint each outer garment over its base.
void preview(UIRenderer& ui,const Skins::Pixels& pixels,bool slim,float angle,glm::vec4 area) {
    const float c=std::cos(angle),s=std::sin(angle);
    const float scale=std::min(area.z/1.25f,area.w/1.96f);
    const glm::vec3 eye{s,0,-c};
    const auto project=[&](glm::vec3 p) {
        return glm::vec2(area.x+area.z*.5f+scale*(-c*p.x-s*p.z),
                         area.y+area.w*.5f+scale*(p.y-.9f));
    };
    std::array<int,6> order{Skins::Head,Skins::Body,Skins::LeftArm,Skins::RightArm,Skins::LeftLeg,Skins::RightLeg};
    const auto depth=[&](int part) {
        const auto f=Skins::surface(part,Skins::Top,false,slim);
        return glm::dot(eye,f.origin+.5f*(f.across+f.down));
    };
    std::stable_sort(order.begin(),order.end(),[&](int a,int b){return depth(a)<depth(b);});
    for(int part:order) for(bool outer:{false,true}) for(int side=0;side<4;++side) {
        const auto f=Skins::surface(part,side,outer,slim);
        const float facing=glm::dot(f.normal,eye);
        if(facing<=.001f) continue;
        auto r=f.uv;
        const auto start=project(f.origin);
        const float dx=(project(f.origin+f.across).x-start.x)/r.w;
        const float dy=-f.down.y*scale/r.h;
        for(int y=0;y<r.h;++y) for(int x=0;x<r.w;) {
            const float light=.65f+.35f*facing;
            const auto col=colorAt(pixels,r.x+x,r.y+y,light);
            int end=x+1;
            while(end<r.w && colorAt(pixels,r.x+end,r.y+y,light)==col) ++end;
            if(col.a>0) ui.drawRect(start.x+x*dx,start.y-(y+1)*dy,dx*(end-x),dy,col);
            x=end;
        }
    }
}
void portrait(UIRenderer& ui,const Skins::Appearance& skin,float x,float y,float size) {
    auto p=Skins::visible(skin);
    float step=size/8;
    for(int v=0;v<8;++v) for(int u=0;u<8;++u) {
        auto color=colorAt(p,40+u,8+v,1);
        if(!color.a) color=colorAt(p,8+u,8+v,1);
        ui.drawRect(x+step*u,y+step*(7-v),step,step,color);
    }
}
}

SkinMenu::SkinMenu(Skins::Library& lib,Localization& localization,platform::Clipboard* clipboard,
                   std::function<void()> close,std::function<void()> apply,
                   std::function<std::future<Platform::SkinFile>()> picker)
    :library(lib),loc(localization),back(std::move(close)),changed(std::move(apply)),
     pick(std::move(picker)),input({},1024,clipboard) {
    select(library.current());
    if(!library.readable()) message=loc.text("skin.storage");
}
std::string SkinMenu::name(size_t i) const {
    return i<Skins::Custom?loc.text("skin.outfit"+std::to_string(i)):library.entries()[i].name;
}
void SkinMenu::select(size_t i) {
    index=i;
    page=i/pageSize;
    draft=library.entries()[i].skin;
    mode=Mode::Browse;
    message.clear();
    rebuild();
}
void SkinMenu::navigate(int delta) {
    if(mode!=Mode::Browse || pending.valid()) return;
    const size_t count=(library.entries().size()+pageSize-1)/pageSize;
    page=delta<0?(page+count-1)%count:(page+1)%count;
    message.clear();
    rebuild();
}
bool SkinMenu::wantsTextInput() const {return mode==Mode::Rename || mode==Mode::Path;}
void SkinMenu::rebuild() {
    onPointerCancel();
    buttons.clear();
    pixels=Skins::visible(draft);
    if(mode!=Mode::Browse) {
        buttons.emplace_back(loc.text("common.cancel"),[this]{mode=Mode::Browse;rebuild();});
        buttons.emplace_back(loc.text(mode==Mode::Delete?"skin.delete":"skin.save"),[this]{submit();});
        buttons.back().setDanger(mode==Mode::Delete);
        focus=0;
    } else {
        buttons.emplace_back("<",[this]{navigate(-1);});
        buttons.emplace_back(">",[this]{navigate(1);});
        for(size_t i=page*pageSize;i<(page+1)*pageSize;++i) {
            buttons.emplace_back("",[this,i]{select(i);});
            buttons.back().setEnabled(i<library.entries().size());
            buttons.back().setPrimary(index==i);
        }
        buttons.emplace_back(loc.text("skin.import"),[this]{
            if(!pending.valid()) { message.clear(); pending=pick(); rebuild(); }
        });
        buttons.emplace_back(loc.text("skin.rename"),[this]{
            mode=Mode::Rename;input.setText(name(index));input.selectAll();rebuild();
        });
        buttons.back().setEnabled(index>=Skins::Custom);
        buttons.emplace_back(loc.text("skin.delete"),[this]{mode=Mode::Delete;rebuild();});
        buttons.back().setEnabled(index>=Skins::Custom);
        buttons.emplace_back(loc.text(draft.slim?"skin.slim":"skin.wide"),[this]{draft.slim=!draft.slim;rebuild();});
        for(int i=0;i<Skins::Count;++i) {
            const bool on=(draft.layers&(1<<i))!=0;
            buttons.emplace_back(std::string(on?"[+] ":"[-] ")+loc.text(std::string("skin.")+labels[i]),
                [this,i]{draft.layers^=uint8_t(1<<i);rebuild();});
            buttons.back().setPrimary(on);
        }
        buttons.emplace_back(loc.text("common.back"),back);
        buttons.emplace_back(loc.text("skin.apply"),[this]{submit();});
        buttons.back().setPrimary(true);
        if(pending.valid()) for(size_t i=0;i<buttons.size();++i) buttons[i].setEnabled(i==16);
    }
    focus=std::clamp(focus,0,int(buttons.size())-1);
    buttons[focus].setSelected(true);
}
void SkinMenu::importFile(const std::vector<uint8_t>& bytes) {
    try {
        auto skin=Skins::decode(bytes);
        if(library.add(loc.text("skin.title")+" "+std::to_string(library.entries().size()-Skins::Custom+1),skin)) {
            select(library.entries().size()-1);
            return;
        }
        message=loc.text("skin.storage");
    } catch(const std::invalid_argument&) { message=loc.text("skin.invalid"); }
    rebuild();
}
void SkinMenu::tick(float dt) {
    Menu::tick(dt);
    if(!pending.valid() || pending.wait_for(std::chrono::seconds(0))!=std::future_status::ready) return;
    auto file=pending.get();
    using Status=Platform::SkinFile::Status;
    if(file.status==Status::Selected) {importFile(file.bytes);return;}
    if(file.status==Status::Unavailable) {
#if defined(__linux__) && !defined(__ANDROID__)
        mode=Mode::Path;input.setText("");
#else
        message=loc.text("skin.invalid");
#endif
    } else if(file.status==Status::Failed) message=loc.text("skin.invalid");
    rebuild();
}
void SkinMenu::submit() {
    if(pending.valid()) return;
    const auto action=mode;
    mode=Mode::Browse;
    if(action==Mode::Path) {
        const auto& path=input.text();
        std::ifstream in(std::filesystem::path(std::u8string(path.begin(),path.end())),std::ios::binary);
        std::vector<uint8_t> bytes(Skins::MaxFile+1);
        in.read(reinterpret_cast<char*>(bytes.data()),std::streamsize(bytes.size()));
        bytes.resize(size_t(in.gcount()));
        importFile(bytes);
        return;
    }
    const bool ok=action==Mode::Delete ? library.remove(index) : action==Mode::Rename ?
        library.rename(index,input.text()) : library.apply(index,draft.slim,draft.layers);
    if(!ok) {message=loc.text("skin.storage");rebuild();return;}
    if(action!=Mode::Rename) changed();
    if(action==Mode::Delete) select(library.current());
    else { message.clear();rebuild(); }
}

void SkinMenu::render(UIRenderer& ui,int width,int height) {
    const auto glass=drawBackdrop(ui,float(width),float(height),MenuBackdrop::Blocks);
    const bool tall=height>width*1.15f;
    const float w=tall?392.f:792.f,h=tall?764.f:444.f;
    UiCanvasFit fit(float(width),float(height),w,h,6);
    const float k=fit.scale;
    const auto label=[&](const std::string& value,float x,float y,float space,float size) {
        const float font=UiTheme::fittedScale(ui,value,size*k,space*k);
        UiTheme::textWithShadow(ui,value,fit.x+(x+space*.5f)*k-ui.measureText(value,font).x*.5f,
                                fit.y+y*k,font,UiTheme::TEXT);
    };
    const auto button=[&](size_t i,float x,float y,float bw,float bh) {
        auto& b=buttons.at(i);
        b.setPosition(fit.x+x*k,fit.y+y*k);
        b.setSize(bw*k,bh*k);
        prepareButton(b);
        b.render(ui);
    };
    if(mode!=Mode::Browse) {
        const float x=(w-380)*.5f,y=h*.5f-60;
        UiTheme::panel(ui,fit.x+x*k,fit.y+y*k,380*k,180*k);
        label(loc.text(mode==Mode::Delete?"skin.confirm":mode==Mode::Path?"skin.path":"skin.rename"),x+12,y+128,356,1.45f);
        if(wantsTextInput()) {
            auto text=input.text();
            text.insert(input.cursor(),"|");
            label(text,x+12,y+85,356,1.4f);
        } else label(name(index),x+12,y+85,356,1.4f);
        button(0,x+12,y+12,174,46);
        button(1,x+194,y+12,174,46);
        return;
    }
    const float panelX=tall?0:400, panelY=tall?442.f:0.f;
    UiTheme::panel(ui,fit.x,fit.y,392*k,444*k);
    if(tall) UiTheme::panel(ui,fit.x,fit.y+450*k,392*k,314*k);
    else UiTheme::panel(ui,fit.x+400*k,fit.y,392*k,444*k);
    label(loc.text("skin.title")+"  /  "+loc.text(page?"skin.mine":"skin.builtin"),66,401,260,1.5f);
    button(0,12,392,46,40);
    button(1,334,392,46,40);
    for(size_t slot=0;slot<pageSize;++slot) {
        const size_t i=page*pageSize+slot;
        const float x=12+slot*94.f;
        if(i>=library.entries().size()) continue;
        button(2+slot,x,292,86,90);
        portrait(ui,library.entries()[i].skin,fit.x+(x+19)*k,fit.y+326*k,48*k);
        label(name(i),x+4,300,78,1.05f);
        if(library.current()==i) UiTheme::rounded(ui,fit.x+(x+8)*k,fit.y+316*k,70*k,3*k,k,UiTheme::ACCENT);
    }
    button(6,12,241,120,43);
    button(7,136,241,120,43);
    button(8,260,241,120,43);
    button(9,12,190,368,43);
    for(int i=0;i<Skins::Count;++i) button(10+i,12+(i%2)*187.f,142-(i/2)*47.f,181,41);
    label(message.empty()?loc.text("skin.current")+" · "+name(library.current()):message,12,17,368,1.05f);
    const float viewH=tall?194.f:320.f;
    viewport={fit.x+(panelX+12)*k,fit.y+(panelY+78)*k,368*k,viewH*k};
    preview(ui,pixels,draft.slim,angle,viewport);
    label(name(index)+" · "+loc.text("skin.drag"),panelX+12,h-36,368,1.15f);
    button(16,panelX+12,panelY+14,142,46);
    button(17,panelX+162,panelY+14,218,46);
}

bool SkinMenu::capturesPointerDrag(double x,double y) const {
    return mode==Mode::Browse && x>=viewport.x && x<=viewport.x+viewport.z &&
           y>=viewport.y && y<=viewport.y+viewport.w;
}
void SkinMenu::onPointerCancel() {
    dragging=false;
    pressed=-1;
    cancelButtons(buttons);
}
void SkinMenu::onMouseMove(double x,double y) {
    pointerFocus(x,y);
    if(dragging) {angle+=float(x-lastX)*.018f;lastX=x;}
}
void SkinMenu::onMouseButton(int button,ButtonAction action,double x,double y) {
    if(button!=MouseButton::Left) return;
    if(action==ButtonAction::Press) {
        onPointerCancel();
        if(capturesPointerDrag(x,y)) {dragging=true;lastX=x;return;}
        for(size_t i=0;i<buttons.size();++i)
            if(buttons[i].isEnabled() && buttons[i].containsPoint(float(x),float(y))) {
                pressed=int(i);
                buttons[i].setPressed(true);
                break;
            }
    } else if(action==ButtonAction::Release) {
        int i=pressed;
        onPointerCancel();
        if(i>=0 && buttons[i].containsPoint(float(x),float(y))) buttons[i].activate();
    }
}
void SkinMenu::onChar(unsigned int code) {
    if(!wantsTextInput() || code<32 || code==127) return;
    std::string text;
    appendUtf8(text,code);
    input.insert(text);
}
void SkinMenu::onKeyPress(int key,int mods) {
    navigationFocus();
    if(key==Key::Escape) {
        if(mode==Mode::Browse) {auto close=back;close();}
        else {mode=Mode::Browse;rebuild();}
        return;
    }
    if(wantsTextInput()) {
        const bool ctrl=(mods&KeyModifier::Control)!=0;
        if(key==Key::Enter) submit();
        else if(key==Key::Left) input.moveLeft();
        else if(key==Key::Right) input.moveRight();
        else if(key==Key::Delete) input.eraseForward();
        else if(key==Key::Backspace) input.backspace();
        else if(ctrl && key==Key::A) input.selectAll();
        else if(ctrl && key==Key::V) input.pasteClipboard();
        return;
    }
    if(key==Key::Up || key==Key::Down || key==Key::Tab) {
        do {
            if(key==Key::Up || (key==Key::Tab && (mods&KeyModifier::Shift))) navigateUp(buttons,focus);
            else navigateDown(buttons,focus);
        } while(!buttons[focus].isEnabled());
    } else if(key==Key::Left || key==Key::Right) angle+=key==Key::Left?-.3f:.3f;
    else if(key==Key::Enter || key==Key::Space) activateSelected(buttons,focus);
}
void SkinMenu::onScroll(double offset) {
    if(offset!=0) navigate(offset>0?-1:1);
}
