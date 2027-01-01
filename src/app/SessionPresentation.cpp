#include "app/SessionPresentation.h"
#include "world/WorldRuntime.h"

#include "app/DimensionSimulation.h"
#include "entity/EntityPresenter.h"

#include <algorithm>
#include <utility>

void SessionPresentation::reset() {
    scene.reset();
    invalidatePose();
    particles.clear();
    lightningEvents.clear();
    clearEvents();
}

void SessionPresentation::beginTick(const Player& actor, const DimensionSimulation& runtime, const FishingView& line) {
    // The live actor can move or disappear before a suspended tick resumes.
    if (!scene) {
        scene = std::make_unique<Scene>(actor, runtime.daylight, runtime.weather, line);
    } else {
        scene->actor = actor;
        scene->day = runtime.daylight;
        scene->sky = runtime.weather;
        scene->line = line;
    }
    if (runtime.presenter) runtime.presenter->beginTick(runtime.entities);
}

void SessionPresentation::commitPose(glm::dvec3 position) {
    previous = hasPose ? current : position;
    current = position;
    hasPose = true;
}

glm::dvec3 SessionPresentation::cameraOffset(glm::dvec3 position, double alpha) const {
    const auto delta = current - previous;
    if (!hasPose || glm::dot(delta, delta) > 16 || glm::distance(position, current) > 4) return {};
    return glm::mix(previous, current, std::clamp(alpha, 0., 1.)) - position;
}

void SessionPresentation::interpolateEntities(const DimensionSimulation& runtime, glm::dvec3 position,
                                               double alpha, bool paused) const {
    if (!runtime.presenter) return;
    const bool interpolate = hasPose && !paused && glm::distance(position, current) <= 4;
    runtime.presenter->setInterpolation(interpolate ? alpha : 1.);
}

void SessionPresentation::setVisuals(const EnhancedVisualSettings& visuals, VisualQuality quality) {
    particles.setEnhancedVisuals(visuals, quality);
}

void SessionPresentation::update(DimensionSimulation& runtime, glm::dvec3 position, float dt, uint64_t seed) {
    particles.update(runtime.world, position, dt, runtime.weather.rainGradient(), seed ^ runtime.ticks,
                     runtime.world.dimension(), runtime.daylight.evaluate().daylight);
    for (auto& event : lightningEvents) event.seconds -= dt;
    std::erase_if(lightningEvents, [](const LightningEvent& event) { return event.seconds <= 0; });
}

void SessionPresentation::clearEvents() {
    pending.clear();
    pickupPending = levelPending = false;
}

void SessionPresentation::presentHostExperience(const Player& actor, const SessionFeedback& feedback) {
    if (feedback.playExperience && actor.experiencePickups() != observedPickups)
        feedback.playExperience(actor.experienceLevelSounds() != observedLevels);
    observedPickups = actor.experiencePickups();
    observedLevels = actor.experienceLevelSounds();
}

void SessionPresentation::observeExperience(uint64_t pickups, uint64_t levels, bool initial) {
    if (!initial) {
        pickupPending |= pickups > observedPickups;
        levelPending |= levels > observedLevels;
    }
    observedPickups = pickups;
    observedLevels = levels;
}

void SessionPresentation::presentExperience(const SessionFeedback& feedback) {
    if (pickupPending && feedback.playExperience) feedback.playExperience(levelPending);
    pickupPending = levelPending = false;
}

void SessionPresentation::presentFishing(FishingEventKind kind, glm::dvec3 position, bool self,
                                         const SessionFeedback& feedback) {
    if (self && feedback.playFishing && kind != FishingEventKind::Approach) feedback.playFishing(kind);
    if (kind == FishingEventKind::Splash || kind == FishingEventKind::Bite || kind == FishingEventKind::Approach)
        particles.emitFishingSplash(position, kind == FishingEventKind::Bite);
    if (self && kind == FishingEventKind::Bite && feedback.rumble) feedback.rumble(.4f, 160);
}

void SessionPresentation::presentLightning(glm::dvec3 position, glm::dvec3 listener,
                                           const SessionFeedback& feedback, bool replica) {
    lightningEvents.push_back({position, .5f});
    particles.appendLightning(position);
    const auto delta = position - listener;
    const auto distance = static_cast<float>(glm::length(delta));
    if (feedback.playThunder)
        feedback.playThunder(std::clamp(static_cast<float>(delta.x) / 32, -1.f, 1.f),
                             std::clamp(1 - distance / 160, .18f, 1.f));
    if (feedback.rumble && (!replica || distance < 64))
        feedback.rumble(std::clamp(1 - distance / 48, .12f, .8f), 220);
}

void SessionPresentation::enqueue(const Lan::GameEvent& event) {
    if (pending.size() < 256) pending.push_back(event);
}

void SessionPresentation::presentEvents(DimensionId dimension, glm::dvec3 listener, const SessionFeedback& feedback,
                                        uint64_t owner, std::optional<uint64_t> epoch) {
    auto events = std::exchange(pending, {});
    for (const auto& event : events) {
        if (event.dimension != dimension || (epoch && event.epoch != *epoch)) continue;
        const bool self = event.owner == owner;
        const auto delta = event.position - listener; const float distance = static_cast<float>(glm::length(delta));
        switch (event.kind) {
        case Lan::EventKind::BlockBreak:
            if (self && hooks.blockBreakFeedback) hooks.blockBreakFeedback(glm::ivec3(event.position), event.block);
            else particles.emitBlockBreak(glm::ivec3(event.position), event.block);
            break;
        case Lan::EventKind::Critical: if (!self || event.flags) particles.emitCriticalHit(event.position); break;
        case Lan::EventKind::Sweep: if (!self || event.flags) particles.emitSweepAttack(event.position); break;
        case Lan::EventKind::Combat:
            if (self && hooks.combatFeedback) hooks.combatFeedback({static_cast<AttackKind>(event.flags), event.amount, event.position, {}});
            break;
        case Lan::EventKind::Damage:
            if (self && hooks.damageFeedback) hooks.damageFeedback(event.amount);
            break;
        case Lan::EventKind::Defense:
            if (self && hooks.defenseFeedback) hooks.defenseFeedback({0, event.amount, (event.flags & 1) != 0, (event.flags & 2) != 0});
            break;
        case Lan::EventKind::Fishing:
            presentFishing(static_cast<FishingEventKind>(event.flags), event.position, self, feedback);
            break;
        case Lan::EventKind::Explosion:
            particles.emitExplosion(event.position);
            if (feedback.playExplosion) feedback.playExplosion(std::clamp(static_cast<float>(delta.x) / 24, -1.0f, 1.0f), std::clamp(1 - distance / 96, .16f, 1.0f));
            if (feedback.rumble && distance < 32) feedback.rumble(std::clamp(1 - distance / 20, .15f, 1.0f), 260);
            break;
        case Lan::EventKind::Lightning:
            presentLightning(event.position, listener, feedback, true);
            break;
        case Lan::EventKind::Workstation:
            if (distance < 16 && feedback.playWorkstation) feedback.playWorkstation(event.flags);
            break;
        case Lan::EventKind::Interaction:
            if (distance < 16 && feedback.playBlockInteraction) feedback.playBlockInteraction(event.flags & 1, event.flags & 2, event.flags & 4);
            break;
        }
    }
}
