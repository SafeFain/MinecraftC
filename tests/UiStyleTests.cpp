#include "ui/UIGeometry.h"
#include "ui/UIColor.h"
#include "ui/UILayout.h"
#include "ui/UIStyle.h"
#include "ui/ExperienceHud.h"
#include "ui/MainMenuBrand.h"
#include "ui/SettingsMenu.h"
#include <cstdlib>
#include <iostream>

namespace {
void require(bool condition,const char* message) {
    if (!condition) { std::cerr<<"FAILED: "<<message<<'\n';std::exit(1); }
}
struct Rect { float x,y,w,h; };
struct BackgroundCanvas {
    struct Quad {
        glm::vec4 bounds,color,end;
        std::array<glm::vec2,4> corners;
    };
    double time=0;
    std::vector<Quad> quads;
    double animationTime() const { return time; }
    void drawRect(float x,float y,float w,float h,const glm::vec4& color) {
        drawQuad({{{x,y},{x+w,y},{x+w,y+h},{x,y+h}}},color,color);
    }
    void drawQuad(const std::array<glm::vec2,4>& corners,const glm::vec4& start,const glm::vec4& end) {
        auto lo=corners[0],hi=lo;
        for (auto p:corners) {
            lo=glm::min(lo,p);
            hi=glm::max(hi,p);
        }
        quads.push_back({{lo,hi-lo},start,end,corners});
    }
};
struct BrandCanvas : BackgroundCanvas {
    Rect label{};
    glm::vec2 measureText(const std::string& text,float scale) {
        return {static_cast<float>(text.size())*8*scale,12*scale};
    }
    void renderTextAlpha(const std::string& text,float x,float y,float scale,const glm::vec3&,float) {
        const auto size=measureText(text,scale);label={x,y,size.x,size.y};
    }
};
}

int main() {
    for (float width:{168.0f,248.0f,360.0f,448.0f}) for (bool compact:{false,true}) {
        for (const auto& subtitle:{std::string("A C++ Voxel Engine"),std::string("C++ 体素引擎"),
                                   std::string("محرك فوكسل بلغة C++"),std::string(100,'W')}) {
            BrandCanvas brand;
            const float bottom=UiTheme::mainMenuBrand(brand,20,180,width,subtitle,compact);
            require(bottom>20 && bottom<180,"brand reserves bounded vertical space even in compact menus");
            require(!brand.quads.empty() && brand.quads.size()<1000,"wordmark geometry has a fixed small budget");
            for (const auto& quad:brand.quads) {
                require(quad.bounds.x>=20 && quad.bounds.y>=bottom-.001f &&
                        quad.bounds.x+quad.bounds.z<=20+width+.001f &&
                        quad.bounds.y+quad.bounds.w<=180+.001f,
                        "wordmark outlines, extrusion and plaque fit their complete reserved area");
            }
            require(brand.label.x>=20 && brand.label.x+brand.label.w<=20+width &&
                    brand.label.y>=bottom && brand.label.y+brand.label.h<180,
                    "localized and long taglines fit inside the reserved brand area");
        }
    }
    for (auto size:{glm::vec2(960,600),glm::vec2(640,240),glm::vec2(320,640),glm::vec2(1,1)}) {
        for (double time:{0.0,12.0,60.0,86400.0}) {
            BackgroundCanvas first{time,{}},repeat{time,{}},next{time+1.0/60,{}},later{time+6,{}};
            UiTheme::menuBackground(first,size.x,size.y);
            UiTheme::dirtBackground(repeat,size.x,size.y);
            UiTheme::menuBackground(next,size.x,size.y);
            UiTheme::menuBackground(later,size.x,size.y);
            require(!first.quads.empty() && first.quads.size()<=200 &&
                    first.quads.size()==next.quads.size() && first.quads.size()==later.quads.size(),
                    "background geometry stays bounded across sizes and time");
            require(first.quads.size()==repeat.quads.size(),"shared backgrounds use identical geometry");
            bool moved=false,recolored=false,rotated=false;
            for (size_t i=0;i<first.quads.size();++i) {
                const auto& quad=first.quads[i];
                require(quad.bounds==repeat.quads[i].bounds && quad.color==repeat.quads[i].color &&
                        quad.corners==repeat.quads[i].corners && quad.end==repeat.quads[i].end,
                        "same background time reproduces output without advancing it");
                for (int component=0;component<4;++component) {
                    const auto a=quad.corners[component];
                    const auto ab=quad.corners[(component+1)%4]-a;
                    const auto ac=quad.corners[(component+2)%4]-a;
                    require(ab.x*ac.y>ab.y*ac.x,"each face has consistent winding and nonzero area");
                    require(glm::length(a-next.quads[i].corners[component])<std::min(size.x,size.y)*.001f,
                            "each projected vertex moves continuously");
                    const auto& after=later.quads[i].corners;
                    rotated|=glm::length(ab-(after[(component+1)%4]-after[component]))>size.x*.001f;
                    require(quad.end[component]>=0 && quad.end[component]<=1 &&
                            std::abs(quad.end[component]-next.quads[i].end[component])<.002f,
                            "gradient endpoints stay valid and continuous");
                    require(std::isfinite(quad.bounds[component]) && std::isfinite(quad.color[component]) &&
                            quad.color[component]>=0 && quad.color[component]<=1,"background has finite valid geometry and colors");
                    require(std::abs(quad.color[component]-next.quads[i].color[component])<.002f,
                            "background brightness changes smoothly");
                }
                require(quad.bounds.z>0 && quad.bounds.w>0,"background rectangles have positive area");
                require(glm::length(glm::vec2(quad.bounds-next.quads[i].bounds))<std::min(size.x,size.y)*.001f,
                        "background drifts smoothly even after a long session");
                moved|=quad.bounds!=later.quads[i].bounds;
                recolored|=quad.color!=later.quads[i].color;
            }
            require(rotated,"cube edges turn as they drift");
            require(moved && recolored,"background both drifts and changes brightness over time");
        }
    }
    BackgroundCanvas empty;
    UiTheme::menuBackground(empty,0,600);UiTheme::menuBackground(empty,320,-1);
    require(empty.quads.empty(),"empty background dimensions produce no geometry");
    const auto linear=uiLinearColor({.5f,.04045f,1,.6f},.5f);
    require(std::abs(linear.r-.214041f)<.00001f&&std::abs(linear.g-.0031308f)<.00001f&&
            linear.b==1&&linear.a==.3f,"authored sRGB and opacity convert exactly once");
    std::vector<UiMeshVertex> vertices;
    std::vector<uint32_t> indices;
    appendRoundedRect(vertices,indices,10,20,200,48,6,{1,1,1,.6f});
    require(!vertices.empty() && vertices.size()<=100 && !indices.empty() && indices.size()<=400,"rounded geometry is bounded");
    for (uint32_t index:indices) require(index<vertices.size(),"valid rounded indices");
    for (const auto& v:vertices) {
        require(std::isfinite(v.position.x)&&std::isfinite(v.position.y),"finite rounded vertices");
        require(v.position.x>=9.24f&&v.position.x<=210.76f&&
                v.position.y>=19.24f&&v.position.y<=68.76f,"rounded coverage stays near bounds");
        require(v.color.a==0 || std::abs(v.color.a-.6f)<.001f,"true alpha coverage");
    }
    const size_t before=vertices.size();
    appendRoundedRect(vertices,indices,0,0,-1,0,6,{1,1,1,1});
    require(vertices.size()==before,"invalid rectangles produce no geometry");
    vertices.clear();indices.clear();
    appendRoundedRect(vertices,indices,0,0,2,1,10,{1,1,1,1});
    require(!vertices.empty() && !indices.empty(),"tiny rounded surfaces produce geometry");
    for (const auto& v:vertices) require(std::isfinite(v.position.x) && std::isfinite(v.position.y),"tiny rounded surfaces are safe");

    for (auto size:{glm::vec2(960,600),glm::vec2(320,640),glm::vec2(640,240),glm::vec2(240,320)}) {
        for (auto design:{glm::vec2(600,470),glm::vec2(460,480),glm::vec2(460,560),glm::vec2(360,400)}) {
            const UiCanvasFit fit(size.x,size.y,design.x,design.y);
            const Rect panel=fit.transform(Rect{0,0,design.x,design.y});
            require(panel.x>0&&panel.y>0&&panel.x+panel.w<size.x&&
                    panel.y+panel.h<size.y,"fitted screen respects all margins");

        }
        const UiSurvivalLayout bar(size.x);
        require(bar.heartX(0)==bar.x && std::abs(bar.foodX(0)+8*bar.pixel-bar.x-bar.width)<.001f,
                "health and hunger anchor to opposite hotbar edges");
        require(bar.xpY>bar.y+bar.height && bar.iconsY-bar.pixel>bar.xpY+8*bar.scale,
                "hunger jitter clears XP and hotbar");
        BrandCanvas hud;
        Experience xp;
        xp.restore(Experience::MAX_LEVEL,0);
        renderExperienceHud(hud,xp,bar);
        require(hud.label.x>bar.heartX(9)+8*bar.pixel && hud.label.x+hud.label.w<bar.foodX(9),
                "even the longest level fits between status icons");
        require(bar.x>0&&bar.x+bar.width<size.x,"nine hotbar slots fit narrow screens");
    }
    require(!chatFitsHotbar(640,180) && chatFitsHotbar(640,480) &&
            chatInputBottom(640,180)>25 && chatInputBottom(640,480)>UiSurvivalLayout(640).iconsY+44,
            "compact chat protects health and full chat clears armor");
    const auto narrow=settingsButtonLayout(320,550,13,true,true);
    require(narrow.columns==1&&narrow.rowCount==12,"portrait settings exclude the fixed footer from content");
    require(settingsGridNeighbor(3,13,0,1,true,1)==4&&
            settingsGridNeighbor(0,13,0,-1,true,1)==12&&
            settingsGridNeighbor(3,13,1,0,true,1)==3,"single-column focus follows visible order");
    const auto shortLayout=settingsButtonLayout(320,190,13,false,true);
    require(shortLayout.visibleRows<shortLayout.rowCount,"short settings scroll rather than overflow");
    const auto last=settingsButtonPosition(shortLayout,12,13,true,
        static_cast<int>(shortLayout.rowCount-shortLayout.visibleRows));
    const auto initialBack=settingsButtonPosition(shortLayout,12,13,true,0);
    require(last==initialBack&&last.y>0,"Back never moves when content scrolls");
    for (auto size:{glm::vec2(960,600),glm::vec2(320,180),glm::vec2(320,640)}) {
        const UiMenuFooter footer(size.x,size.y);
        require(footer.x>0&&footer.x+footer.width<size.x&&
                footer.y>0&&footer.contentBottom>footer.y+footer.height,
                "screen footer remains bounded and reserves content clearance");
    }

    require(uiTextLineCapacity(240,18+86+8,25)==5 &&
            uiTextLineCapacity(80,18+86+8,25)==0,
            "chat history fits the space above multiline input and keyboard");
    UiTransition feedback;
    for (int i=0;i<10;++i) feedback.tick(.01f,true,.1f);
    require(feedback.value>.999f,"feedback reaches its duration independent of frame rate");
    feedback.tick(.05f,false,.1f);
    require(std::abs(feedback.value-.5f)<.001f,"feedback reverses without a discontinuity");
    feedback.tick(-1,true,.1f);
    require(std::abs(feedback.value-.5f)<.001f,"negative time does not advance animation");

    for (int rate : {30,60,120,200}) {
        UiFeedback widget;
        for (int i=0;i<rate;++i) widget.sample(i,1.0f/rate,true,false,false);
        require(widget.hoverAmount()==1,"hover settles at every supported frame rate");
        const auto hovered=widget.hoverAmount();
        widget.sample(rate-1,1,false,false,false);
        require(widget.hoverAmount()==hovered,"duplicate draw cannot advance interaction time");
        widget.activate();
        widget.sample(rate,1.0f/rate,false,false,false);
        require(widget.pressAmount()>.8f,"a tap between frames retains visible feedback");
        for (int i=rate+1;i<rate*2;++i) widget.sample(i,1.0f/rate,false,false,false);
        require(widget.hoverAmount()==0&&widget.pressAmount()==0,
                "hover and activation feedback settle after release");
    }
    const std::vector<Rect> fittedSlots{{12,20,18,18},{34,20,18,18},{12,42,18,18}};
    require(uiDirectionalNeighbor(fittedSlots,0,1,0)==1 &&
            uiDirectionalNeighbor(fittedSlots,0,0,1)==2 &&
            uiDirectionalNeighbor(fittedSlots,0,0,0)==0 &&
            uiDirectionalNeighbor(fittedSlots,0,-1,0)==0,
            "small fitted slots navigate by their real centers and stop at edges");
    std::cout<<"Modern UI geometry, responsive layout and transitions passed\n";
}
