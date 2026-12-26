#pragma once

// ── Modern block UI theme ─────────────────────────────────────────────────────────
//
// Shared, backend-neutral visual theme for every menu, inventory, container
// and HUD surface.  Surfaces use rounded colored geometry
// and smooth text so all UI elements share identical output without
// any new texture assets.  Every helper is a template over any object that
// exposes drawRect/drawRoundedRect/renderTextAlpha/measureText (UIRenderer and its backend).

#include <glm/glm.hpp>
#include <glm/common.hpp>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cmath>
#include <initializer_list>
#include <string>
#include <vector>

#include "game/Item.h"
#include "game/Localization.h"
#include "game/TextWrap.h"
#include "ui/UILayout.h"
#include "renderer/UIRenderBackend.h"

namespace UiTheme {

// Shared logical-pixel design tokens. Item/status sprites remain pixel art.
inline constexpr float PANEL_RADIUS = 10.0f;
inline constexpr float BUTTON_RADIUS = 6.0f;
inline constexpr float SLOT_RADIUS = 4.0f;
inline constexpr float BODY_SCALE = 1.15f;
inline constexpr float TITLE_SCALE = 2.4f;
inline constexpr float CAPTION_SCALE = 0.9f;
inline constexpr glm::vec4 INK(0.055f,0.071f,0.086f,1);
inline constexpr glm::vec4 BORDER(0.23f,0.29f,0.34f,1);
inline constexpr glm::vec4 PANEL(0.133f,0.169f,0.20f,0.98f);
inline constexpr glm::vec4 PANEL_DEEP(0.09f,0.114f,0.137f,0.98f);
inline constexpr glm::vec4 BUTTON(0.18f,0.224f,0.263f,1);
inline constexpr glm::vec4 BUTTON_HOVER(0.235f,0.294f,0.333f,1);
inline constexpr glm::vec4 BUTTON_SELECTED(0.20f,0.32f,0.29f,1);
inline constexpr glm::vec4 BUTTON_PRESSED(0.115f,0.169f,0.165f,1);
inline constexpr glm::vec4 BUTTON_DANGER(0.36f,0.18f,0.20f,1);
inline constexpr glm::vec4 BUTTON_DANGER_HOVER(0.48f,0.22f,0.24f,1);
inline constexpr glm::vec4 ACCENT(0.396f,0.788f,0.569f,1);
inline constexpr glm::vec4 ACCENT_DIM(0.23f,0.46f,0.35f,1);
inline constexpr glm::vec4 SLOT(0.09f,0.122f,0.145f,1);
inline constexpr glm::vec4 SLOT_HOVER(0.18f,0.25f,0.27f,1);
inline constexpr glm::vec3 TEXT(0.929f,0.949f,0.961f);
inline constexpr glm::vec3 TEXT_DIM(0.655f,0.702f,0.745f);
inline constexpr glm::vec3 TEXT_TITLE = TEXT;
inline constexpr glm::vec3 TEXT_HOVER(0.91f,1.0f,0.95f);
inline constexpr glm::vec4 OVERLAY(0.025f,0.04f,0.05f,0.64f);
inline constexpr glm::vec4 TOOLTIP_FILL(0.075f,0.102f,0.122f,0.98f);

// ── Widget states ──────────────────────────────────────────────────────────

enum class WidgetState : uint8_t {
    Normal = 0,
    Hover,
    Selected,
    Pressed
};

inline constexpr glm::vec4 PX_TRANSPARENT(0.0f, 0.0f, 0.0f, 0.0f);

inline constexpr std::array<glm::vec4, 10> ARROW_PALETTE{{
    PX_TRANSPARENT,
    ACCENT,                                    // 1 arrow body
    INK,                                     // 2 arrow outline
    PX_TRANSPARENT, PX_TRANSPARENT, PX_TRANSPARENT, PX_TRANSPARENT,
    PX_TRANSPARENT, PX_TRANSPARENT, PX_TRANSPARENT}};

inline constexpr const char* ARROW_RIGHT[] = {
    "..1",
    ".11",
    "111",
    ".11",
    "..1"};

// ── Small primitives ───────────────────────────────────────────────────────

inline glm::vec4 withAlpha(glm::vec4 color, float alpha) {
    color.a *= alpha;
    return color;
}

template <class T>
inline void rect(T& ui, float x, float y, float w, float h,
                 const glm::vec4& color) {
    if (w <= 0.0f || h <= 0.0f) return;
    ui.drawRect(x, y, w, h, color);
}

template <class T>
inline void textWithShadow(T& ui, const std::string& text, float x, float y,
                           float scale, const glm::vec3& color,
                           float alpha = 1.0f, float = 1.0f, float = -1.0f) {
    if (!text.empty()) ui.renderTextAlpha(text,x,y,scale,color,alpha);
}

template <class T>
inline float fittedScale(T& ui,const std::string& label,float scale,float width) {
    const float measured=ui.measureText(label,scale).x;
    return measured>width && measured>0 ? scale*std::max(0.0f,width)/measured : scale;
}

template <class T>
inline void rounded(T& ui,float x,float y,float w,float h,float radius,
                    const glm::vec4& color) {
    if (w>0 && h>0) ui.drawRoundedRect(x,y,w,h,radius,color);
}

template <class T>
inline void outline(T& ui,float x,float y,float w,float h,float radius,
                    const glm::vec4& fill,const glm::vec4& border,float thickness=1) {
    rounded(ui,x,y,w,h,radius,border);
    rounded(ui,x+thickness,y+thickness,w-2*thickness,h-2*thickness,
            std::max(0.0f,radius-thickness),fill);
}

// Retained helper name for existing slider handles; now a flat rounded surface.
template <class T>
inline void beveledBody(T& ui,float x,float y,float w,float h,
                        const glm::vec4& fill,bool pressed,float alpha=1) {
    outline(ui,x,y,w,h,BUTTON_RADIUS,withAlpha(fill,alpha),
            withAlpha(pressed?ACCENT_DIM:BORDER,alpha));
}

// The generic theme is also used by inventory canvases without backdrop access.
template <class T>
inline bool glassEnabled(T& ui) {
    if constexpr (requires { ui.menuGlass(); }) return ui.menuGlass();
    else return false;
}

template <class T>
inline bool glassSurface(T& ui, const UiGlassStyle& style) {
    if constexpr (requires { ui.menuGlass(); ui.drawGlass(style); }) {
        if (ui.menuGlass()) {
            ui.drawGlass(style);
            return true;
        }
    }
    return false;
}

template <class T>
inline void panel(T& ui,float x,float y,float w,float h,
                  const glm::vec4& fill=PANEL,const std::string& title={},
                  float titleScale=1.6f,float alpha=1) {
    UiGlassStyle glass;
    glass.panel = true;
    glass.bounds = {x,y,w,h};
    glass.radius = std::min(24.f,.25f*std::min(w,h));
    glass.tint = {.12f,.15f,.19f,.31f};
    glass.opacity = alpha;
    const bool transparent = glassEnabled(ui);
    rounded(ui,x,y-3,w,h,transparent ? glass.radius : PANEL_RADIUS+1,glm::vec4(0,0,0,.16f*alpha));
    if (!glassSurface(ui,glass))
        outline(ui,x,y,w,h,PANEL_RADIUS,withAlpha(fill,alpha),withAlpha(BORDER,alpha*.7f));
    if (title.empty() || h<34) return;
    const float headH=std::min(38.0f,h*.28f);
    titleScale=fittedScale(ui,title,titleScale,w-32);
    const auto size=ui.measureText(title,titleScale);
    textWithShadow(ui,title,x+16,y+h-headH+(headH-size.y)*.5f,titleScale,TEXT,alpha);
    rect(ui,x+16,y+h-headH,w-32,1,withAlpha(BORDER,alpha*.65f));
}

template <class T>
inline void button(T& ui,float x,float y,float w,float h,
                   const std::string& label,WidgetState state,bool danger=false,
                   float textScale=0,float alpha=1,float hoverBlend=-1,
                   float pressBlend=-1,bool primary=false,float bottomInset=0,
                   UiFeedback* feedback=nullptr,bool detached=false) {
    if (w<=0 || h<=0) return;
    if (feedback) feedback->sample(ui.frameSerial(),ui.frameDelta(),
        state==WidgetState::Hover,state==WidgetState::Selected,state==WidgetState::Pressed);
    const float hover=feedback?feedback->hoverAmount():hoverBlend<0?
        (state==WidgetState::Hover||state==WidgetState::Selected||state==WidgetState::Pressed?1:0):hoverBlend;
    const float press=feedback?feedback->pressAmount():pressBlend<0?(state==WidgetState::Pressed?1:0):pressBlend;
    const float focus=feedback?feedback->focusAmount():(state==WidgetState::Selected?1.0f:0.0f);
    const auto normal=danger?BUTTON_DANGER:primary?ACCENT_DIM:BUTTON;
    const auto lit=danger?BUTTON_DANGER_HOVER:primary?glm::vec4(.28f,.58f,.43f,1):BUTTON_HOVER;
    glm::vec4 fill=glm::mix(normal,lit,hover);
    fill=glm::mix(fill,danger?BUTTON_DANGER:BUTTON_PRESSED,press);
    const auto light=danger?glm::vec4(.96f,.49f,.48f,1):ACCENT;
    const auto border=glm::mix(BORDER,light,std::max({hover*.85f,focus,press}));
    // Only the drawn body contracts; its hit rectangle stays fixed.
    const float inset=std::min(1.0f,std::min(w,h)*.04f)*press;
    UiGlassStyle glass;
    glass.bounds = {x+inset,y+inset,w-2*inset,h-2*inset};
    glass.radius = std::min(10.f,h*.29f);
    // Detached footer actions need their own contrast against the world.
    glass.tint = detached ? glm::vec4(.16f,.20f,.24f,.92f) :
        danger ? glm::vec4(.53f,.25f,.26f,.56f) :
        primary ? glm::vec4(.25f,.47f,.42f,.55f) : glm::vec4(.40f,.44f,.48f,.245f);
    glass.opacity = alpha;
    glass.hover = hover;
    glass.focus = focus;
    glass.press = press;
    if (!glassSurface(ui,glass)) {
        rounded(ui,x,y-2+press,w,h,BUTTON_RADIUS,glm::vec4(0,0,0,.15f*alpha*(1-.7f*press)));
        outline(ui,x+inset,y+inset,w-2*inset,h-2*inset,BUTTON_RADIUS,
                withAlpha(fill,alpha),withAlpha(border,alpha),1+std::max(hover,focus));
    }
    if (textScale<=0) textScale=std::clamp((h-bottomInset-12)/14,0.85f,1.35f);
    textScale=fittedScale(ui,label,textScale,w-2*std::min(12.0f,w*.08f));
    const auto size=ui.measureText(label,textScale);
    textWithShadow(ui,label,x+(w-size.x)*.5f,y+(h-size.y+bottomInset)*.5f-press,
                   textScale,glm::mix(TEXT,TEXT_HOVER,hover),alpha);
}

template <class T>
inline void hudGlass(T& ui,float x,float y,float w,float h,float opacity=1) {
    const float radius=std::min(12.f,h*.28f);
    rounded(ui,x,y-2,w,h,radius,{0,0,0,.16f*opacity});
    rounded(ui,x,y,w,h,radius,{.055f,.106f,.14f,.74f*opacity});
    rounded(ui,x+radius,y+h-1,w-2*radius,1,0,{.86f,.98f,1,.42f*opacity});
}

template <class T>
inline void slot(T& ui,float x,float y,float w,float h,WidgetState state,
                 const glm::vec4& fill=SLOT,float alpha=1,UiFeedback* feedback=nullptr) {
    if (feedback) feedback->sample(ui.frameSerial(),ui.frameDelta(),
        state==WidgetState::Hover,state==WidgetState::Selected,state==WidgetState::Pressed);
    const float hover=feedback?feedback->hoverAmount():(state==WidgetState::Hover?1.0f:0.0f);
    const float focus=feedback?feedback->focusAmount():(state==WidgetState::Selected?1.0f:0.0f);
    const float press=feedback?feedback->pressAmount():(state==WidgetState::Pressed?1.0f:0.0f);
    const float light=std::max({hover*.85f,focus,press});
    outline(ui,x,y,w,h,SLOT_RADIUS,
            withAlpha(glm::mix(glm::mix(fill,SLOT_HOVER,hover),BUTTON_PRESSED,press),alpha),
            withAlpha(glm::mix(BORDER,ACCENT,light),alpha),1+std::max(hover,focus));
}

template <class T>
inline void progressBar(T& ui,float x,float y,float w,float h,float fraction,
                        const glm::vec4& color,float alpha=1) {
    if (w<=0 || h<=0) return;
    fraction=std::clamp(fraction,0.0f,1.0f);
    rounded(ui,x,y,w,h,std::min(4.0f,h*.5f),withAlpha(SLOT,alpha));
    const float filled=(w-2)*fraction;
    if (filled>0 && h>2)
        rounded(ui,x+1,y+1,filled,h-2,std::min(3.0f,(h-2)*.5f),withAlpha(color,alpha));
}

template <class T>
inline void scrollBar(T& ui,float x,float y,float w,float h,
                      int offset,int visible,int total) {
    if (h<=0 || total<=visible) return;
    rounded(ui,x,y,w,h,w*.5f,SLOT);
    const float thumbH=std::min(h,std::max(12.0f,h*std::max(0,visible)/std::max(1,total)));
    const float fraction=std::clamp(static_cast<float>(offset)/std::max(1,total-visible),0.0f,1.0f);
    rounded(ui,x,y+(h-thumbH)*(1-fraction),w,thumbH,w*.5f,ACCENT_DIM);
}

// ── Pixel sprites ──────────────────────────────────────────────────────────
//
// Each string is one top-down sprite row; '.' is transparent and '1'..'9'
// index into a 10-entry palette.

template <class T>
inline void spriteRows(T& ui, float x, float y, float px,
                       const char* const* rows, size_t rowCount,
                       const std::array<glm::vec4, 10>& palette,
                       float alpha) {
    int row = static_cast<int>(rowCount) - 1;
    for (size_t r = 0; r < rowCount; ++r) {
        const char* line = rows[r];
        for (int col = 0; line[col] != '\0'; ++col) {
            const char c = line[col];
            if (c < '0' || c > '9') continue;
            const glm::vec4& color = palette[static_cast<size_t>(c - '0')];
            if (color.a <= 0.0f) continue;
            rect(ui, x + static_cast<float>(col) * px,
                 y + static_cast<float>(row) * px, px, px,
                 withAlpha(color, alpha));
        }
        --row;
    }
}

template <class T, size_t N>
inline void sprite(T& ui, float x, float y, float px,
                   const char* const (&rows)[N],
                   const std::array<glm::vec4, 10>& palette,
                   float alpha = 1.0f) {
    spriteRows(ui, x, y, px, rows, N, palette, alpha);
}

template <class T>
inline void sprite(T& ui, float x, float y, float px,
                   std::initializer_list<const char*> rows,
                   const std::array<glm::vec4, 10>& palette,
                   float alpha = 1.0f) {
    spriteRows(ui, x, y, px, rows.begin(), rows.size(), palette, alpha);
}

inline constexpr std::array<glm::vec4, 10> HEART_PALETTE{{
    PX_TRANSPARENT,
    glm::vec4(.13f,.035f,.08f,1), glm::vec4(.98f,.16f,.25f,1),
    glm::vec4(1,.83f,.79f,1), glm::vec4(.68f,.045f,.18f,1),
    glm::vec4(.29f,.19f,.24f,1), glm::vec4(.44f,.31f,.36f,1),
    PX_TRANSPARENT, PX_TRANSPARENT, PX_TRANSPARENT}};

inline constexpr std::array<glm::vec4, 10> HUNGER_PALETTE{{
    PX_TRANSPARENT,
    glm::vec4(.15f,.07f,.04f,1), glm::vec4(.96f,.47f,.12f,1),
    glm::vec4(1,.81f,.39f,1), glm::vec4(.71f,.25f,.07f,1),
    glm::vec4(.31f,.23f,.18f,1), glm::vec4(.48f,.37f,.28f,1),
    glm::vec4(1,.94f,.74f,1), glm::vec4(.82f,.67f,.47f,1), PX_TRANSPARENT}};

inline constexpr std::array<glm::vec4, 10> ARMOR_PALETTE{{
    PX_TRANSPARENT,
    glm::vec4(0.10f, 0.12f, 0.15f, 1.0f),   // 1 outline
    glm::vec4(0.62f, 0.70f, 0.78f, 1.0f),   // 2 steel
    glm::vec4(0.88f, 0.93f, 0.97f, 1.0f),   // 3 highlight
    PX_TRANSPARENT, PX_TRANSPARENT, PX_TRANSPARENT, PX_TRANSPARENT,
    PX_TRANSPARENT, PX_TRANSPARENT}};

inline constexpr std::array<glm::vec4, 10> BUBBLE_PALETTE{{
    PX_TRANSPARENT,
    glm::vec4(0.03f, 0.10f, 0.16f, 1.0f),   // 1 outline
    glm::vec4(0.10f, 0.22f, 0.34f, 1.0f),   // 2 shell
    glm::vec4(0.45f, 0.78f, 1.0f, 1.0f),    // 3 water
    PX_TRANSPARENT, PX_TRANSPARENT, PX_TRANSPARENT, PX_TRANSPARENT,
    PX_TRANSPARENT, PX_TRANSPARENT}};

inline constexpr std::array<glm::vec4, 10> FLAME_PALETTE{{
    PX_TRANSPARENT,
    glm::vec4(0.35f, 0.12f, 0.02f, 1.0f),   // 1 outline
    glm::vec4(1.0f, 0.45f, 0.06f, 1.0f),    // 2 orange
    glm::vec4(1.0f, 0.85f, 0.25f, 1.0f),    // 3 yellow
    glm::vec4(1.0f, 0.98f, 0.90f, 1.0f),    // 4 core
    PX_TRANSPARENT, PX_TRANSPARENT, PX_TRANSPARENT, PX_TRANSPARENT,
    PX_TRANSPARENT}};

inline constexpr std::array<glm::vec4, 10> JOY_PALETTE{{
    PX_TRANSPARENT,
    glm::vec4(0.85f, 0.82f, 0.75f, 1.0f),   // 1 light
    glm::vec4(0.10f, 0.09f, 0.08f, 1.0f),   // 2 ink
    PX_TRANSPARENT, PX_TRANSPARENT, PX_TRANSPARENT, PX_TRANSPARENT,
    PX_TRANSPARENT, PX_TRANSPARENT, PX_TRANSPARENT}};

inline constexpr const char* HEART_FULL[] = {
    ".11..11.",
    "13311221",
    "13222221",
    "12222241",
    ".122241.",
    ".122441.",
    "..1441..",
    "...11..."};
inline constexpr const char* HEART_HALF[] = {
    ".11..11.",
    "13311551",
    "13225551",
    "12225551",
    ".122561.",
    ".124561.",
    "..1461..",
    "...11..."};
inline constexpr const char* HEART_EMPTY[] = {
    ".11..11.",
    "15511551",
    "15555551",
    "15555551",
    ".155561.",
    ".155661.",
    "..1661..",
    "...11..."};
inline constexpr const char* HUNGER_FULL[] = {
    "...1111.",
    "..133221",
    "..132241",
    "..122241",
    ".174441.",
    "177111..",
    "1781....",
    ".11....."};
inline constexpr const char* HUNGER_HALF[] = {
    "...1111.",
    "..155221",
    "..152241",
    "..152241",
    ".174441.",
    "177111..",
    "1781....",
    ".11....."};
inline constexpr const char* HUNGER_EMPTY[] = {
    "...1111.",
    "..155551",
    "..155551",
    "..155561",
    ".156661.",
    "155111..",
    "1561....",
    ".11....."};

inline constexpr const char* ARMOR_FULL[] = {
    ".222222.",
    "23333332",
    "23333332",
    "23333332",
    "2.2332.2",
    "2.2332.2",
    "23333332"};
inline constexpr const char* ARMOR_HALF[] = {
    ".222222.",
    "2333...2",
    "2333...2",
    "2333...2",
    "2.23.2.2",
    "2.23.2.2",
    "2333...2"};
inline constexpr const char* ARMOR_EMPTY[] = {
    ".222222.",
    "2......2",
    "2......2",
    "2......2",
    "2..22..2",
    "2..22..2",
    "2......2"};

inline constexpr const char* BUBBLE_FULL[] = {
    "..222..",
    ".23332.",
    "23...32",
    "2.....2",
    "2.....2",
    ".2...2.",
    "..222.."};
inline constexpr const char* BUBBLE_EMPTY[] = {
    "..222..",
    ".2...2.",
    "2.....2",
    "2.....2",
    "2.....2",
    ".2...2.",
    "..222.."};

inline constexpr const char* FLAME[] = {
    "...11...",
    "..1221..",
    "..1221..",
    ".123321.",
    ".1234321",
    ".1234321",
    ".123321.",
    "..1221..",
    "..1221..",
    "...11..."};

inline constexpr const char* RING_16[] = {
    "................",
    ".....111111.....",
    "...1111111111...",
    "..111......111..",
    "..11........11..",
    ".11..........11.",
    ".11..........11.",
    ".11..........11.",
    ".11..........11.",
    ".11..........11.",
    ".11..........11.",
    "..11........11..",
    "..111......111..",
    "...1111111111...",
    ".....111111.....",
    "................"};

inline constexpr const char* DISC_16[] = {
    "................",
    "................",
    "................",
    ".....111111.....",
    "....11111111....",
    "...1111111111...",
    "...1111111111...",
    "...1111111111...",
    "...1111111111...",
    "...1111111111...",
    "...1111111111...",
    "....11111111....",
    ".....111111.....",
    "................",
    "................",
    "................"};

// ── Scenic backgrounds ─────────────────────────────────────────────────────

// Fixed-count voxel-inspired geometry; time is shared across menu transitions.
// Sine paths never wrap at an edge or depend on frame rate or draw count.
template <class T>
inline void menuBackground(T& ui,float w,float h,bool glass = false) {
    if (w<=0 || h<=0) return;
    const double time=ui.animationTime();
    ui.drawQuad({{{0,0},{w,0},{w,h},{0,h}}}, {.075f,.37f,.35f,1}, {.10f,.245f,.38f,1});

    // Authored centers in canvas space, back to front. Scale edges by the
    // shorter dimension so changing aspect ratio never stretches a cube.
    struct Cube { float x, y, edge; };
    constexpr std::array<Cube,24> cubes{{
        {.08f,.76f,.062f}, {.22f,.47f,.042f}, {.44f,.91f,.050f}, {.37f,.17f,.070f},
        {.51f,.53f,.045f}, {.62f,.77f,.062f}, {.77f,.38f,.075f}, {.88f,.84f,.044f},
        {.97f,.19f,.055f}, {.68f,.09f,.042f}, {.14f,.23f,.096f}, {.32f,.70f,.082f},
        {.43f,.34f,.108f}, {.56f,.04f,.090f}, {.94f,.60f,.106f}, {.76f,.95f,.092f},
        {.66f,.46f,.115f}, {.27f,.02f,.126f}, {.03f,.48f,.141f}, {.21f,.93f,.168f},
        {.53f,.74f,.195f}, {.83f,.18f,.180f}, {.035f,.05f,.221f}, {.985f,.97f,.210f}
    }};
    const float unit=std::min(w,h);
    for (size_t i=0;i<cubes.size();++i) {
        const auto& cube=cubes[i];
        const float depth=static_cast<float>(i)/static_cast<float>(cubes.size()-1);
        const double phase=static_cast<double>(i)*2.399963;
        const double t=time*(.115+.075*depth)+phase;
        const float sway=static_cast<float>(std::sin(t));
        const float lift=static_cast<float>(std::cos(.81*t+phase));
        const float light=.5f+.5f*static_cast<float>(std::sin(1.34*t));
        const glm::vec2 center=glm::vec2(w*cube.x,h*cube.y)
            + glm::vec2(sway,lift)*unit*(.018f+.041f*depth);

        // Orthographic basis. Limit the yaw and pitch to keep the same three
        // faces visible throughout the turn, including at direction changes.
        const float yaw=.7854f+.32f*static_cast<float>(std::sin(.73*t+phase));
        const float pitch=.48f+.105f*lift;
        const float edge=unit*cube.edge;
        const glm::vec2 right=edge*glm::vec2(std::cos(yaw),std::sin(yaw)*std::sin(pitch));
        const glm::vec2 left=edge*glm::vec2(-std::sin(yaw),std::cos(yaw)*std::sin(pitch));
        const glm::vec2 down(0,-edge*std::cos(pitch));
        const glm::vec2 front=center-(left+right+down)*.5f;
        const glm::vec2 l=front+left, r=front+right;
        const float alpha=(.085f+.40f*depth*depth)*(.86f+.14f*light)*(glass?1.f:.86f);
        const float mint=.5f+.5f*sway;
        ui.drawQuad({l+down,front+down,front,l},
                    {.09f,.54f,.59f,alpha*.64f},{.29f,.83f,.83f-.12f*mint,alpha});
        ui.drawQuad({front+down,r+down,r,front},
                    {.045f,.23f,.36f,alpha},{.12f,.59f,.69f-.15f*mint,alpha});
        ui.drawQuad({front,r,r+left,l},
                    {.57f,.97f,.94f,alpha},{.30f,.77f,.91f-.18f*mint,alpha});

        // Fade the three highlights inward, within the same white UI batch.
        const float inset=std::min(.06f,1.6f/std::max(edge,1.f));
        const auto glint=[&](glm::vec2 a,glm::vec2 b,glm::vec2 offset) {
            ui.drawQuad({a,b,b+offset*inset,a+offset*inset},
                        {.82f,1,.98f,alpha*.68f},{.82f,1,.98f,0});
        };
        glint(front,l,down);
        glint(r,front,down);
        glint(front,front+down,right);
    }
    // Keep the exposed title and footer legible over passing highlights.
    ui.drawQuad({{{0,h},{0,0},{w*.52f,0},{w*.52f,h}}},
                {.035f,.12f,.18f,.35f},{.035f,.12f,.18f,0});
    rect(ui,0,0,w,std::min(32.0f,h),glm::vec4(.07f,.16f,.21f,.30f));
}

template <class T>
inline void dirtBackground(T& ui,float w,float h) { menuBackground(ui,w,h); }

// Rounded-corner darkening for dramatic screens (death, sleeping).
template <class T>
inline void vignette(T& ui, float w, float h, const glm::vec4& color,
                     int bands = 6, float step = 18.0f) {
    for (int i = 0; i < bands; ++i) {
        const float a = color.a * (1.0f - static_cast<float>(i) / bands);
        const glm::vec4 c(color.r, color.g, color.b, a);
        rect(ui, 0.0f, i * step, w, step, c);
        rect(ui, 0.0f, h - (i + 1) * step, w, step, c);
        rect(ui, i * step, (i + 1) * step, step, h - 2.0f * (i + 1) * step, c);
        rect(ui, w - (i + 1) * step, (i + 1) * step, step,
             h - 2.0f * (i + 1) * step, c);
    }
}

// ── Tooltips ───────────────────────────────────────────────────────────────

inline std::string tooltipDetail(const ItemStack& stack,
                                 const Localization* localization) {
    if (stack.empty()) return {};
    const auto& props = getItemProps(stack.id);
    std::string detail = localization ? localization->itemName(stack.id)
                                      : props.name;
    auto number = [](float value) {
        const float rounded = std::round(value);
        if (std::abs(value - rounded) < 0.001f)
            return std::to_string(static_cast<int>(rounded));
        std::string text = std::to_string(value);
        while (!text.empty() && text.back() == '0') text.pop_back();
        if (!text.empty() && text.back() == '.') text.pop_back();
        return text;
    };
    if (stack.count > 1) detail += " x" + std::to_string(stack.count);
    if (props.maxDurability) {
        detail += "  " +
            std::to_string(props.maxDurability -
                           std::min(props.maxDurability, stack.damage)) +
            "/" + std::to_string(props.maxDurability);
    } else if (props.kind == ItemKind::Armor) {
        detail += "  " + (localization ? localization->text("tooltip.armor")
                                       : std::string("Armor"));
    }
    if (props.attackDamage > 0.0f && props.attackSpeed > 0.0f) {
        detail += "  " +
            (localization
                 ? localization->format("tooltip.damage",
                    {number(props.attackDamage)})
                 : "Damage " + number(props.attackDamage));
        detail += "  " +
            (localization
                 ? localization->format("tooltip.attack_speed",
                    {number(props.attackSpeed)})
                 : "Speed " + number(props.attackSpeed));
    } else if (props.food > 0) {
        detail += "  " +
            (localization
                 ? localization->format("tooltip.food", {std::to_string(props.food)})
                 : "Food +" + std::to_string(props.food));
    }
    if (!stack.components.customName().empty()) detail = stack.components.customName() + "\n" + detail;
    for (const auto* levels : {&stack.components.enchantments,&stack.components.storedEnchantments}) for (size_t i = 0; i < ENCHANTMENTS.size(); ++i) {
        const auto id = static_cast<EnchantmentId>(i); const auto level = levels->level(id); if (!level) continue;
        const auto key = std::string(ENCHANTMENTS[i].key); const auto label = localization ? localization->text("enchantment." + key.substr(key.find(':')+1)) : key;
        detail += "\n" + label; if (ENCHANTMENTS[i].maximumLevel > 1) detail += " " + std::to_string(level);
    }
    return detail;
}

template <class T>
inline void tooltip(T& ui, float x, float y, const std::string& text,
                    float scale = 0.9f, const std::vector<std::string>& redTerms = {}) {
    if (text.empty()) return;
    const float width=std::max(1.0f,ui.canvasWidth()-32.0f);
    const auto lines=wrapTextPixels(text,width,[&](const std::string& value){
        return ui.measureText(value,scale).x;
    });
    std::string wrapped;
    for (const auto& line:lines) { if (!wrapped.empty()) wrapped+='\n';wrapped+=line; }
    auto size=ui.measureText(wrapped,scale);
    if (size.y+16>ui.canvasHeight()-8) {
        scale*=std::max(1.0f,ui.canvasHeight()-24.0f)/std::max(1.0f,size.y);
        size=ui.measureText(wrapped,scale);
    }
    x=std::clamp(x,4.0f,std::max(4.0f,ui.canvasWidth()-size.x-20));
    y=std::clamp(y,4.0f,std::max(4.0f,ui.canvasHeight()-size.y-20));
    panel(ui,x,y,size.x+16,size.y+16,TOOLTIP_FILL);
    const float step = size.y / std::max<size_t>(1,lines.size());
    float baseline = y + 8 + size.y - step;
    bool curse = false;
    for (const auto& line : lines) {
        if (std::any_of(redTerms.begin(),redTerms.end(),[&](const std::string& term) { return line.find(term) != std::string::npos; })) curse = true;
        else if (!line.empty()) curse = false;
        textWithShadow(ui,line,x+8,baseline,scale,curse ? glm::vec3(1,.3f,.3f) : TEXT);
        baseline -= step;
    }
}

} // namespace UiTheme
