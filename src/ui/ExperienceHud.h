#pragma once
#include "game/Experience.h"
#include "ui/UIStyle.h"

// Shared by the gameplay HUD and real Vulkan readback regression.
template<class Renderer>
inline void renderExperienceHud(Renderer& renderer, const Experience& experience,
                                const UiSurvivalLayout& bar) {
    const float s = bar.scale;
    const float y = bar.xpY;
    const float inner = bar.width - 4*s;
    const float filled = static_cast<float>(experience.progress()) * inner;
    renderer.drawRect(bar.x, y, bar.width, 8*s, {.035f,.055f,.035f,1});
    renderer.drawRect(bar.x+2*s, y+2*s, inner, 4*s, {.16f,.22f,.14f,1});
    if (filled > 0) {
        renderer.drawRect(bar.x+2*s, y+2*s, filled, 4*s, {.30f,.70f,.06f,1});
        renderer.drawRect(bar.x+2*s, y+4*s, filled, 2*s, {.67f,1,.19f,1});
    }
    for (int i = 1; i < 18; ++i)
        renderer.drawRect(bar.x+2*s+inner*i/18.f-s, y+2*s, 2*s, 4*s, {.03f,.06f,.02f,.55f});

    if (experience.level() == 0) return;
    const auto label = std::to_string(experience.level());
    const float scale = UiTheme::fittedScale(renderer, label, 1.25f*s, bar.centerWidth-6*s);
    const auto size = renderer.measureText(label, scale);
    const float x = bar.x + (bar.width-size.x)*.5f;
    const float baseline = std::max(y+10*s, bar.iconsY + (8*bar.pixel-size.y)*.5f);
    for (const auto offset : {glm::vec2(-s,0), glm::vec2(s,0), glm::vec2(0,-s), glm::vec2(0,s)})
        renderer.renderTextAlpha(label,x+offset.x,baseline+offset.y,scale,{.035f,.09f,.02f},1);
    renderer.renderTextAlpha(label,x,baseline,scale,{.64f,1,.22f},1);
}
