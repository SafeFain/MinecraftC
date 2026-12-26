#include "app/LocalTickInput.h"

#include <cmath>
#include <utility>

void LocalTickInput::queueLook(glm::vec2 angles) {
    if (!std::isfinite(angles.x) || !std::isfinite(angles.y)) return;
    m_preview = angles;
    // A button between two looks must see the orientation at the time of the click.
    if (!m_actions.empty() && m_actions.back().kind == Action::Kind::Look)
        m_actions.back().angles = angles;
    else
        m_actions.push_back({Action::Kind::Look, angles});
}

void LocalTickInput::queueButton(bool use, ButtonAction action) {
    m_actions.push_back({use ? Action::Kind::Use : Action::Kind::Attack, {}, 0, action});
}

void LocalTickInput::queueSlot(int slot) {
    m_actions.push_back({Action::Kind::Slot, {}, slot});
}

std::vector<LocalTickInput::Action> LocalTickInput::takeActions() {
    // Detach before dispatch so callbacks enqueue for the next tick.
    m_preview.reset();
    return std::exchange(m_actions, {});
}

void LocalTickInput::accumulateMovement(const InputState& input) {
    if (!m_movement) m_movement.emplace();
    m_movement->accumulate(input);
}

void LocalTickInput::finishMovement() {
    if (m_movement) m_movement->beginFrame();
}
