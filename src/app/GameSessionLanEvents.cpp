#include "app/GameSession.h"
#include <algorithm>

void GameSession::broadcastGameEvent(Lan::GameEvent event, bool ownerOnly, bool locally) {
    if (!hostingLan()) return;
    if (locally && dimension == event.dimension && (!ownerOnly || event.owner == 0)) {
        presentation.enqueue(event);
    }
    if (lanEventsSent >= 128) return;
    ++lanEventsSent;
    for (auto [id, guest] : guests.ordered()) {
        if (guest.profile.dimension != event.dimension || (ownerOnly && event.owner != id)) continue;
        if (!ownerOnly && glm::distance(event.position, guest.player.getPosition()) > std::max(160, guest.radius * 16)) continue;
        event.epoch = guest.chunkEpoch;
        (void)lanHost.send(id, {Lan::MessageType::Event, 0, Lan::encodeGameEvent(event)});
    }
}
void GameSession::bindLanFeedback(Player& owner, uint64_t id) {
    // Each guest owns its player and the callbacks installed on that player.
    auto* guest = guests.find(id);
    auto makeEvent = [this, id, guest](Lan::EventKind kind, glm::dvec3 position) {
        Lan::GameEvent e; e.kind = kind; e.owner = id; e.position = position;
        e.dimension = guest ? guest->profile.dimension : dimension; return e;
    };
    owner.setBlockBreakCallback([this, id, makeEvent](glm::ivec3 position, BlockId block) {
        if (!id && presentation.hooks.blockBreakFeedback) presentation.hooks.blockBreakFeedback(position, block);
        auto event = makeEvent(Lan::EventKind::BlockBreak, position); event.block = block;
        broadcastGameEvent(event, false, id != 0);
    });
    owner.setDamageCallback([this, id, guest, &owner, makeEvent](float amount) {
        if (!id && presentation.hooks.damageFeedback) presentation.hooks.damageFeedback(amount);
        if (guest) finishLanSleep(*guest);
        auto event = makeEvent(Lan::EventKind::Damage, owner.getPosition()); event.amount = amount;
        broadcastGameEvent(event, true, false);
    });
    owner.setDefenseCallback([this, id, &owner, makeEvent](const DamageOutcome& outcome) {
        if (!id && presentation.hooks.defenseFeedback) presentation.hooks.defenseFeedback(outcome);
        auto event = makeEvent(Lan::EventKind::Defense, owner.getPosition()); event.flags = (outcome.blocked ? 1 : 0) | (outcome.shieldBroken ? 2 : 0); event.amount = outcome.appliedDamage;
        broadcastGameEvent(event, true, false);
    });
    owner.setCombatCallback([this, id, &owner, makeEvent](const CombatFeedback& result) {
        if (!id && presentation.hooks.combatFeedback) presentation.hooks.combatFeedback(result);
        auto event = makeEvent(Lan::EventKind::Combat, result.kind == AttackKind::Miss ? owner.getPosition() : result.position); event.flags = static_cast<uint8_t>(result.kind); event.amount = result.damage;
        broadcastGameEvent(event, true, false);
        if (result.kind == AttackKind::Critical || result.kind == AttackKind::Sweep) {
            event.kind = result.kind == AttackKind::Critical ? Lan::EventKind::Critical : Lan::EventKind::Sweep; event.flags = 0; event.position = result.position;
            broadcastGameEvent(event, false, id != 0);
            for (const auto& position : result.sweptPositions) { event.flags = 1; event.position = position; broadcastGameEvent(event, false, id != 0); }
        }
    });
}
