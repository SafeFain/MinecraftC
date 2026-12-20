#include "core/Input.h"

#include <algorithm>
#include <cmath>

namespace {
constexpr const char* ACTION_NAMES[] = {"Move Forward",
                                        "Move Backward",
                                        "Move Left",
                                        "Move Right",
                                        "Jump",
                                        "Sneak",
                                        "Sprint",
                                        "Inventory",
                                        "Open Chat",
                                        "Attack",
                                        "Use",
                                        "Hotbar 1",
                                        "Hotbar 2",
                                        "Hotbar 3",
                                        "Hotbar 4",
                                        "Hotbar 5",
                                        "Hotbar 6",
                                        "Hotbar 7",
                                        "Hotbar 8",
                                        "Hotbar 9",
                                        "Previous Slot",
                                        "Next Slot",
                                        "Change Perspective",
                                        "Drop Item",
                                        "Open Command",
                                        "Pick Block",
                                        "Swap Offhand",
                                        "Toggle Fullscreen",
                                        "Up",
                                        "Down",
                                        "Left",
                                        "Right",
                                        "Confirm",
                                        "Back",
                                        "Send",
                                        "Complete",
                                        "Cancel",
                                        "Pause",
                                        "Swap 1",
                                        "Swap 2",
                                        "Swap 3",
                                        "Swap 4",
                                        "Swap 5",
                                        "Swap 6",
                                        "Swap 7",
                                        "Swap 8",
                                        "Swap 9",
                                        "Drop hovered",
                                        "Swap offhand",
                                        "Close inventory"};
}

std::string gamepadBindingName(const GamepadBinding& binding) {
    if (binding.type == GamepadBindingType::None) return "Unbound";
    if (binding.type == GamepadBindingType::Button)
        return "Button " + std::to_string(binding.code);
    return "Axis " + std::to_string(binding.code) +
        (binding.type == GamepadBindingType::AxisPositive ? " +" : " -");
}

float normalizeGamepadAxis(float value, float deadzone) {
    deadzone = std::clamp(deadzone, 0.0f, 0.95f);
    const float magnitude = std::abs(value);
    if (magnitude <= deadzone) return 0.0f;
    return std::copysign(std::min(1.0f, (magnitude - deadzone) / (1.0f - deadzone)), value);
}

const char* inputActionName(InputAction action) {
    const size_t index = static_cast<size_t>(action);
    return index < INPUT_ACTION_COUNT ? ACTION_NAMES[index] : "Unknown";
}

std::string inputBindingName(const InputBinding& binding) {
    if (binding.device == InputDevice::None) return "Unbound";
    if (binding.device == InputDevice::Mouse)
        return "Mouse " + std::to_string(binding.code + 1);
    if (binding.device == InputDevice::Wheel)
        return binding.code > 0 ? "Wheel Up" : "Wheel Down";
    const char* name = physicalKeyName(binding.code);
    if (name) {
        std::string result(name);
        std::transform(result.begin(), result.end(), result.begin(), ::toupper);
        return result;
    }
    switch (binding.code) {
        case Key::Space: return "Space";
        case Key::LeftShift: return "Left Shift";
        case Key::LeftControl: return "Left Ctrl";
        case Key::Up: return "Up";
        case Key::Down: return "Down";
        case Key::Left: return "Left";
        case Key::Right: return "Right";
        default: return "Key " + std::to_string(binding.code);
    }
}

bool inputActionCanUnbind(InputAction action) {
    return action != InputAction::MoveForward && action != InputAction::MoveBackward &&
           action != InputAction::MoveLeft && action != InputAction::MoveRight &&
           action != InputAction::Jump;
}

void InputState::beginFrame() {
    m_pressed.fill(false);
    m_released.fill(false);
    m_wheelDirection = 0;
}

void InputState::keyEvent(int key, ButtonAction action) {
    if (key >= 0 && key < static_cast<int>(m_keys.size()))
        m_keys[static_cast<size_t>(key)] = action != ButtonAction::Release;
}

void InputState::mouseEvent(int button, ButtonAction action) {
    if (button >= 0 && button < static_cast<int>(m_mouse.size()))
        m_mouse[static_cast<size_t>(button)] = action != ButtonAction::Release;
}

void InputState::scrollEvent(double yOffset) {
    if (yOffset > 0.0) m_wheelDirection = 1;
    else if (yOffset < 0.0) m_wheelDirection = -1;
}

void InputState::clearPhysical() {
    m_keys.fill(false);
    m_mouse.fill(false);
    m_wheelDirection = 0;
}

void InputState::setVirtual(InputAction action, float strength) {
    m_virtual[static_cast<size_t>(action)] = std::clamp(strength, 0.0f, 1.0f);
}

void InputState::clearVirtual() { m_virtual.fill(0.0f); }

void InputState::update(const std::array<InputBinding, INPUT_ACTION_COUNT>& bindings) {
    const int modifiers=(m_keys[224]||m_keys[228]?KeyModifier::Control:0) |
                        (m_keys[225]||m_keys[229]?KeyModifier::Shift:0) |
                        (m_keys[226]||m_keys[230]?KeyModifier::Alt:0) |
                        (m_keys[227]||m_keys[231]?KeyModifier::Super:0);
    for (size_t i = 0; i < bindings.size(); ++i) {
        const auto& binding = bindings[i];
        bool now = false;
        eachBinding(binding, [&](const InputBinding& option) {
            if((modifiers&option.modifier)!=option.modifier) return;
            if (now) return;
            if (option.device == InputDevice::Keyboard && option.code >= 0 &&
                option.code < static_cast<int>(m_keys.size()))
                now = m_keys[static_cast<size_t>(option.code)];
            else if (option.device == InputDevice::Mouse && option.code >= 0 &&
                     option.code < static_cast<int>(m_mouse.size()))
                now = m_mouse[static_cast<size_t>(option.code)];
            else if (option.device == InputDevice::Wheel)
                now = m_wheelDirection == option.code;
            if(now && modifiers && i<=actionIndex(InputAction::Sprint)) {
                auto resolved=resolveAction(bindings,InputContext::Game,[&](const InputBinding& b) {
                    return b.device==option.device && b.code==option.code && (modifiers&b.modifier)==b.modifier;
                });
                now=resolved==InputAction(i);
            }
        });
        m_values[i] = std::max({now ? 1.0f : 0.0f, m_virtual[i], m_gamepad[i]});
        const bool combined = m_values[i] > 0.001f;
        m_pressed[i] = m_pressed[i] || (combined && !m_held[i]);
        m_released[i] = m_released[i] || (!combined && m_held[i]);
        m_held[i] = combined;
    }
}

void InputState::updateGamepad(
        const std::array<GamepadBinding, INPUT_ACTION_COUNT>& bindings,
        const std::array<bool, 32>& buttons, const std::array<float, 16>& axes,
        float deadzone) {
    for (size_t i = 0; i < bindings.size(); ++i) {
        const auto& binding = bindings[i];
        float strongest=0;
        eachBinding(binding,[&](const GamepadBinding& option) {
        if (option.modifier && (option.modifier<1 || option.modifier>32 || !buttons[option.modifier-1])) return;
        float value = 0.0f;
        if (option.type == GamepadBindingType::Button && option.code >= 0 &&
            option.code < static_cast<int>(buttons.size())) {
            value = buttons[static_cast<size_t>(option.code)] ? 1.0f : 0.0f;
        } else if ((option.type == GamepadBindingType::AxisPositive ||
                    option.type == GamepadBindingType::AxisNegative) &&
                   option.code >= 0 && option.code < static_cast<int>(axes.size())) {
            float axis = normalizeGamepadAxis(axes[static_cast<size_t>(option.code)], deadzone);
            if (option.type == GamepadBindingType::AxisNegative) axis = -axis;
            value = std::max(0.0f, axis);
        }
        if(value>0 && i<=actionIndex(InputAction::Sprint)) {
            auto resolved=resolveAction(bindings,InputContext::Game,[&](const GamepadBinding& b) {
                return b.type==option.type && b.code==option.code &&
                    (!b.modifier || (b.modifier>0 && b.modifier<=32 && buttons[b.modifier-1]));
            });
            if(resolved!=InputAction(i)) return;
        }
        strongest=std::max(strongest,value);
        });
        m_gamepad[i] = strongest;
    }
}

bool InputState::held(InputAction action) const { return m_held[static_cast<size_t>(action)]; }
bool InputState::pressed(InputAction action) const { return m_pressed[static_cast<size_t>(action)]; }
bool InputState::released(InputAction action) const { return m_released[static_cast<size_t>(action)]; }
float InputState::value(InputAction action) const { return m_values[static_cast<size_t>(action)]; }
