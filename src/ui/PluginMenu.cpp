#include "ui/PluginMenu.h"
#include "ui/UIRenderer.h"
#include "ui/UIStyle.h"
#include "core/Input.h"
#include "game/ArabicShaper.h"
#include <algorithm>

PluginMenu::PluginMenu(Plugins::PluginManager& manager,Localization& localization,std::function<void()> back)
    : m_manager(manager),m_localization(localization),m_back(std::move(back)){rebuild();}
void PluginMenu::rebuild() {
    m_buttons.clear();m_pressed=-1;
    const auto& plugins=m_manager.plugins();
    m_offset=std::clamp(m_offset,0,std::max(0,static_cast<int>(plugins.size())-m_visible));
    for(int row=0;row<m_visible&&m_offset+row<static_cast<int>(plugins.size());++row) {
        const size_t i=static_cast<size_t>(m_offset+row);const auto& p=plugins[i];
        m_buttons.emplace_back(p.manifest.name+"  "+p.manifest.version,[this,i]{m_manager.setEnabled(i,!m_manager.plugins()[i].enabled);rebuild();});
        std::string detail=m_localization.text(p.manifest.builtin?"plugins.builtin":"plugins.user")+" · "+m_localization.text(p.enabled?"plugins.enabled":"plugins.disabled");
        if(p.status=="Loaded")detail+=" · "+m_localization.text("plugins.loaded");
        else if(p.status=="Restart required")detail+=" · "+m_localization.text("plugins.restart");
#ifdef __ANDROID__
        else if(p.status=="Reimport required")detail+=" · "+m_localization.text("plugins.reimport");
        else if(p.status=="Native startup interrupted")detail+=" · "+m_localization.text("plugins.recovered");
#endif
        else if(p.status!="Disabled"&&!p.status.empty())detail+=" · "+p.status;
        for(const auto& dep:p.manifest.dependencies)detail+=" · "+dep.id;
        m_buttons.back().setDetail(detail);
    }
#ifdef __ANDROID__
    m_buttons.emplace_back(m_localization.text("plugins.import"),[this]{
        std::string labels(languageCode(m_localization.language()));
        for(const auto key:{"plugins.install","plugins.warning","plugins.queued","plugins.invalid",
                            "plugins.back","plugins.data","plugins.native","plugins.dependencies"})
            labels+="|"+m_localization.text(key);
        if(!Platform::openPluginPicker(labels))m_importFailed=true;
    });
#endif
    m_buttons.emplace_back(m_localization.text("plugins.back"),m_back);
    m_selected=std::clamp(m_selected,0,static_cast<int>(m_buttons.size())-1);m_buttons[m_selected].setSelected(true);
}
void PluginMenu::render(UIRenderer& ui,int width,int height) {
    const float w=static_cast<float>(width),h=static_cast<float>(height),panelW=std::min(700.0f,w-32),x=(w-panelW)*.5f;
    const UiMenuFooter footer(width,height);
    const bool compact=height<300;
    const float header=compact?44.f:94.f, textHeight=compact?36.f:52.f;
    const float scale=compact?.85f:1.1f,lineHeight=compact?13.f:17.f;
    std::vector<std::vector<std::string>> descriptions;
    size_t maxLines=0;
    for(const auto& plugin:m_manager.plugins()) {
        auto text=plugin.manifest.description(std::string(languageCode(m_localization.language())));
        if(m_localization.language()==Language::Arabic)text=shapeArabic(text);
        auto lines=text.empty()?std::vector<std::string>{}:wrapTextPixels(text,panelW-52,[&](const std::string& line){return ui.measureText(line,scale).x;});
        if(lines.size()>3){lines.resize(3);lines.back()+="...";}
        maxLines=std::max(maxLines,lines.size());descriptions.push_back(std::move(lines));
    }
    const float gap=compact?4.f:8.f;
    const float available=h-header-footer.contentBottom-gap;
    const float buttonHeight=std::min(available-gap,textHeight+static_cast<float>(maxLines)*lineHeight+gap);
    const float rowHeight=buttonHeight+gap;
    const int visible=std::clamp(static_cast<int>(available/rowHeight),1,8);
    const int rows=std::min(visible,static_cast<int>(descriptions.size()));
    const float top=h-header-.5f*(available-rows*rowHeight);
    const float bottom=top-rows*rowHeight-gap;
    if(visible!=m_visible){m_visible=visible;rebuild();}
    const auto glass = drawBackdrop(ui,w,h,MenuBackdrop::Blocks);
    UiTheme::panel(ui,x,bottom,panelW,top+header-(compact?6.f:14.f)-bottom);
    const auto title=m_localization.text("plugins.title");
    const auto hint=m_localization.text(m_importFailed?"plugins.invalid":"plugins.hint");
    UiTheme::textWithShadow(ui,title,x+16,top+(compact?8.f:44.f),UiTheme::fittedScale(ui,title,compact?1.3f:2.0f,panelW-32),UiTheme::TEXT);
    if(!compact)UiTheme::textWithShadow(ui,hint,x+16,top+16,UiTheme::fittedScale(ui,hint,1.1f,panelW-32),UiTheme::TEXT);
    for(size_t i=0;i<m_buttons.size();++i) {
#ifdef __ANDROID__
        if(i+2>=m_buttons.size()){
            const float half=(footer.width-8)*.5f;
            auto& button=m_buttons[i];
            button.setPosition(footer.x+(i+1==m_buttons.size()?half+8:0),footer.y);
            button.setSize(half,footer.height);prepareButton(button);button.render(ui,true);continue;
        }
#endif
        if(i+1==m_buttons.size()){renderFooter(ui,m_buttons[i],width,height);continue;}
        const float y=top-static_cast<float>(i)*rowHeight-buttonHeight;
        m_buttons[i].setPosition(x+16,y);m_buttons[i].setSize(panelW-32,buttonHeight);
        const size_t index=static_cast<size_t>(m_offset)+i;
        const auto& lines=descriptions[index];
        const float inset=lines.empty()?0.f:buttonHeight-textHeight;
        m_buttons[i].setBottomInset(inset);
        prepareButton(m_buttons[i]);m_buttons[i].render(ui);
        if(m_manager.plugins()[index].enabled)
            UiTheme::rounded(ui,x+19,y+8,3,buttonHeight-16,1.5f,UiTheme::ACCENT);
        const float spacing=lines.empty()?0.f:std::min(lineHeight,inset/static_cast<float>(lines.size()));
        for(size_t line=0;line<lines.size();++line)
            UiTheme::textWithShadow(ui,lines[line],x+26,y+inset-static_cast<float>(line+1)*spacing,
                UiTheme::fittedScale(ui,lines[line],std::min(scale,spacing/14.f),panelW-52),glm::vec3(.8f,.85f,.89f));
    }
    if(static_cast<int>(m_manager.plugins().size())>m_visible)UiTheme::scrollBar(ui,x+panelW-11,bottom+2*gap,4,top-bottom-2*gap,m_offset,m_visible,static_cast<int>(m_manager.plugins().size()));
}
void PluginMenu::onKeyPress(int key,int) {
    navigationFocus();if(key==Key::Escape){m_back();return;}
    if(key==Key::Up){if(m_selected==0&&m_offset>0){--m_offset;rebuild();}else navigateUp(m_buttons,m_selected);}
    else if(key==Key::Down){if(m_selected==std::min(m_visible,static_cast<int>(m_manager.plugins().size())-m_offset)-1&&m_offset+m_visible<static_cast<int>(m_manager.plugins().size())){++m_offset;rebuild();}else navigateDown(m_buttons,m_selected);}
    else if(key==Key::Enter||key==Key::Space)activateSelected(m_buttons,m_selected);
}
void PluginMenu::onMouseMove(double x,double y){pointerFocus(x,y);for(auto& button:m_buttons)button.setHovered(button.containsPoint(static_cast<float>(x),static_cast<float>(y)));}
void PluginMenu::onMouseButton(int button,ButtonAction action,double x,double y) {
    if(button!=MouseButton::Left)return;
    if(action==ButtonAction::Press){for(size_t i=0;i<m_buttons.size();++i)if(m_buttons[i].containsPoint(static_cast<float>(x),static_cast<float>(y))){m_pressed=static_cast<int>(i);m_buttons[i].setPressed(true);break;}}
    else if(action==ButtonAction::Release&&m_pressed>=0){const int i=m_pressed;m_pressed=-1;m_buttons[i].setPressed(false);if(m_buttons[i].containsPoint(static_cast<float>(x),static_cast<float>(y)))m_buttons[i].activate();}
}
void PluginMenu::onScroll(double offset){m_offset+=offset>0?-1:offset<0?1:0;rebuild();}
void PluginMenu::onPointerCancel(){cancelButtons(m_buttons);m_pressed=-1;}
