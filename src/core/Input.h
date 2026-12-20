#pragma once

#include <array>
#include <vector>
#include <cstdint>
#include <string>

#include "core/InputCodes.h"

enum class InputAction : uint8_t {
    MoveForward, MoveBackward, MoveLeft, MoveRight,
    Jump, Sneak, Sprint, Inventory, Command, Attack, Use,
    Hotbar1, Hotbar2, Hotbar3, Hotbar4, Hotbar5,
    Hotbar6, Hotbar7, Hotbar8, Hotbar9,
    PreviousSlot, NextSlot, Perspective,
    DropItem,
    DirectCommand, PickBlock, SwapOffhand, Fullscreen,
    MenuUp, MenuDown, MenuLeft, MenuRight, Confirm, Back, Send, Complete, Cancel,
    Pause, Pack1, Pack2, Pack3, Pack4, Pack5, Pack6, Pack7, Pack8, Pack9,
    PackDrop, PackSwap, PackClose, Count
};

enum class InputDevice : uint8_t { None, Keyboard, Mouse, Wheel };

enum class GamepadBindingType : uint8_t { None, Button, AxisPositive, AxisNegative };

struct GamepadBinding {
    GamepadBindingType type = GamepadBindingType::None;
    int code = 0;

    int modifier = 0; // keyboard mask or one-based pad button
    bool overridden = false;
    std::vector<GamepadBinding> more{};

    bool operator==(const GamepadBinding& other) const {
        return type == other.type && code == other.code && modifier == other.modifier;
    }
};

struct InputBinding {
    InputDevice device = InputDevice::None;
    int code = 0;

    int modifier = 0; // keyboard mask or one-based pad button
    bool overridden = false;
    std::vector<InputBinding> more{};

    bool operator==(const InputBinding& other) const {
        return device == other.device && code == other.code && modifier == other.modifier;
    }
};

constexpr size_t INPUT_ACTION_COUNT = static_cast<size_t>(InputAction::Count);

const char* inputActionName(InputAction action);
std::string inputBindingName(const InputBinding& binding);
std::string gamepadBindingName(const GamepadBinding& binding);
bool inputActionCanUnbind(InputAction action);
float normalizeGamepadAxis(float value, float deadzone);

constexpr size_t actionIndex(InputAction a) { return static_cast<size_t>(a); }
constexpr InputAction inheritedAction(InputAction a) {
    if (a >= InputAction::Pack1 && a <= InputAction::Pack9)
        return InputAction(actionIndex(a)-actionIndex(InputAction::Pack1)+actionIndex(InputAction::Hotbar1));
    if (a==InputAction::PackDrop) return InputAction::DropItem;
    if (a==InputAction::PackSwap) return InputAction::SwapOffhand;
    if (a==InputAction::PackClose) return InputAction::Inventory;
    return a;
}
enum class InputContext { Game, Pack, Menu, Chat };
constexpr InputContext contextFor(InputAction a) {
    if (a>=InputAction::Pack1) return InputContext::Pack;
    if (a==InputAction::Pause || a<InputAction::MenuUp) return InputContext::Game;
    return a<InputAction::Send ? InputContext::Menu : InputContext::Chat;
}
template<class B> using BindingTable = std::array<B, INPUT_ACTION_COUNT>;
template<class B> const B& effectiveBinding(const BindingTable<B>& table, InputAction a) {
    return table[actionIndex(table[actionIndex(a)].overridden ? a : inheritedAction(a))];
}
template<class B, class F> void eachBinding(const B& primary, F visit) {
    visit(primary);
    for (const auto& other : primary.more) visit(other);
}
template<class B, class F>
InputAction resolveAction(const BindingTable<B>& table, InputContext context, F matches) {
    InputAction result=InputAction::Count;
    bool chord=false;
    for (size_t i=0; i<table.size(); ++i) {
        const auto a=InputAction(i);
        if (contextFor(a)!=context && a!=InputAction::Fullscreen) continue;
        eachBinding(effectiveBinding(table,a),[&](const B& b){
            if (matches(b) && (!chord || b.modifier)) {
                result=inheritedAction(a);
                chord=b.modifier!=0;
            }
        });
    }
    return result;
}

struct TouchWidget {
    float x=.5f,y=.5f,size=.1f,opacity=.7f;
    InputAction action=InputAction::Jump;
    int gesture=0; // button, hold, double tap, swipe up/down/left/right
};
class InputState {
public:
    void beginFrame();
    void accumulate(const InputState& next) {
        for(size_t i=0;i<INPUT_ACTION_COUNT;++i) {
            m_pressed[i] = m_pressed[i] || next.m_pressed[i];
            m_released[i] = m_released[i] || next.m_released[i];
        }
        m_held = next.m_held;
        m_values = next.m_values;
    }
    void keyEvent(int key, ButtonAction action);
    void mouseEvent(int button, ButtonAction action);
    void scrollEvent(double yOffset);
    void clearPhysical();
    void setVirtual(InputAction action, float strength);
    void clearVirtual();
    void update(const std::array<InputBinding, INPUT_ACTION_COUNT>& bindings);
    void updateGamepad(const std::array<GamepadBinding, INPUT_ACTION_COUNT>& bindings,
                       const std::array<bool, 32>& buttons,
                       const std::array<float, 16>& axes, float deadzone);

    float value(InputAction action) const;
    bool held(InputAction action) const;
    bool pressed(InputAction action) const;
    bool released(InputAction action) const;

private:
    std::array<bool, Key::Count> m_keys{};
    std::array<bool, MouseButton::Count> m_mouse{};
    std::array<bool, INPUT_ACTION_COUNT> m_held{};
    std::array<bool, INPUT_ACTION_COUNT> m_pressed{};
    std::array<bool, INPUT_ACTION_COUNT> m_released{};
    std::array<float, INPUT_ACTION_COUNT> m_virtual{};
    std::array<float, INPUT_ACTION_COUNT> m_values{};
    std::array<float, INPUT_ACTION_COUNT> m_gamepad{};
    int m_wheelDirection = 0;
};
