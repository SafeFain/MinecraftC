#pragma once

#include "core/Input.h"
#include "core/Touch.h"
#include "ui/UILayout.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <unordered_map>
#include <vector>
#include <glm/glm.hpp>

class UIRenderer;

enum class TouchCommand : uint8_t {
    AttackPress, AttackRelease, UsePress, UseRelease,
    OpenInventory, OpenCommand, Pause, ChangePerspective, SelectHotbar, Press, Release
};

struct TouchCommandEvent {
    TouchCommand command;
    int value = 0;
};

struct TouchControlConfig {
    float sensitivity = 1.5f;
    float size = 1.0f;
    float opacity = 0.65f;
    bool leftHanded = false;
    const std::vector<TouchWidget>* widgets=nullptr;
};

struct TouchRect {
    float x = 0, y = 0, w = 0, h = 0;
    bool contains(float px, float py) const {
        return px >= x && px <= x + w && py >= y && py <= y + h;
    }
};

inline TouchRect widgetRect(const TouchWidget& w,int width,int height) {
    float side=w.size*std::min(width,height);
    return {std::clamp(w.x*width-side/2,0.f,width-side),
            std::clamp(w.y*height-side/2,0.f,height-side),side,side};
}

inline TouchRect touchInventoryCloseRect(int width, int height) {
    constexpr float size = 44.0f;
    constexpr float margin = 18.0f;
    return {std::max(0.0f, static_cast<float>(width) - margin - size),
            std::max(0.0f, static_cast<float>(height) - margin - size), size, size};
}

inline TouchRect touchCommandTabRect(int width, int height) {
    constexpr float buttonWidth = 68.0f;
    constexpr float buttonHeight = 30.0f;
    constexpr float margin = 18.0f;
    return {std::max(0.0f, static_cast<float>(width) - margin - buttonWidth),
            chatInputBottom(width,height)+3, buttonWidth, buttonHeight};
}

class TouchControls {
public:
    void configure(int width, int height, const TouchControlConfig& config);
    std::vector<TouchCommandEvent> onTouch(const TouchEvent& event);
    void applyTo(InputState& input) const;
    glm::vec2 consumeLookDelta();
    void cancelAll();
    void render(UIRenderer& ui) const;
    bool active() const { return !m_touches.empty(); }

private:
    enum class Target : uint8_t {
        Move, Look, Jump, Sneak, Attack, Use, Inventory, Command, Pause,
        Perspective, Hotbar
    };
    struct Capture {
        Target target; glm::vec2 last; int slot=-1;
        int widget=-1;
        double started=0;
        bool fired=false;
    };
    std::unordered_map<int,double> m_lastTap;
public:
    std::vector<TouchCommandEvent> pollGestures(double now);
private:
    double m_time=0;

    int m_width = 1, m_height = 1;
    TouchControlConfig m_config;
    TouchRect m_moveArea, m_jump, m_sneak, m_attack, m_use, m_inventory,
              m_command, m_perspective, m_pause;
    std::array<TouchRect, 9> m_hotbar{};
    glm::vec2 m_moveCenter{0.0f};
    float m_moveRadius = 50.0f;
    glm::vec2 m_move{0.0f};
    glm::vec2 m_lookDelta{0.0f};
    std::unordered_map<TouchContactId, Capture, TouchContactHash> m_touches;
    bool m_jumpHeld = false, m_sneakHeld = false;
    mutable std::array<UiFeedback, static_cast<size_t>(Target::Hotbar)> m_feedback{};

    Target targetAt(float x, float y, int& slot) const;
    void updateMove(float x, float y);
    std::vector<TouchCommandEvent> release(Capture capture);
};
