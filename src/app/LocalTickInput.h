#pragma once

#include "core/Input.h"
#include <glm/vec2.hpp>
#include <optional>
#include <vector>

class LocalTickInput {
public:
    struct Action {
        enum class Kind { Look, Slot, Attack, Use } kind;
        glm::vec2 angles{};
        int slot = 0;
        ButtonAction action = ButtonAction::Press;
    };

    glm::vec2 cameraAngles(glm::vec2 current) const { return m_preview.value_or(current); }
    void queueLook(glm::vec2 angles);
    void queueButton(bool use, ButtonAction action);
    void queueSlot(int slot);
    std::vector<Action> takeActions();

    void accumulateMovement(const InputState& input);
    const InputState* movement() const { return m_movement ? &*m_movement : nullptr; }
    void finishMovement();
    void clearMovement() { m_movement.reset(); }

private:
    std::vector<Action> m_actions;
    std::optional<glm::vec2> m_preview;
    std::optional<InputState> m_movement;
};
