#pragma once

#include "core/InputCodes.h"
#include "game/FishingSystem.h"
#include "network/EventProtocol.h"
#include "player/Player.h"
#include "renderer/ParticleSystem.h"
#include "renderer/RenderEnvironment.h"

#include <chrono>
#include <deque>
#include <functional>
#include <memory>
#include <optional>
#include <vector>

struct DimensionSimulation;

struct SessionFeedback {
    std::function<void(float)> setRainVolume;
    std::function<void(float, float)> playExplosion;
    std::function<void(float, float)> playThunder;
    std::function<void(float, uint32_t)> rumble;
    std::function<void(FishingEventKind)> playFishing;
    std::function<void(bool)> playExperience;
    std::function<void(uint8_t)> playWorkstation;
    std::function<void(bool,bool,bool)> playBlockInteraction;
    std::function<void()> playerDied;
    std::function<void()> playerDeathMessage;
    std::function<void()> autosaveMetadataError;
    std::function<void()> autosaveFlushError;
    std::function<void()> sleepStarted;
    std::function<void()> sleepEnded;
    std::function<void()> sleepBlocked;
    std::function<void()> dimensionLoading;
    std::function<void(bool,ButtonAction)> gameplayAction;
    std::function<void()> tickCommitted;
    // A zero slice yields after each resumable stage, including in replay.
    std::optional<std::chrono::nanoseconds> simulationSlice;
};

class SessionPresentation {
public:
    struct LightningEvent {
        glm::dvec3 position{0.0};
        float seconds = 0.0f;
    };
    struct Hooks {
        std::function<void(const glm::ivec3&, BlockId)> blockBreakFeedback;
        std::function<void(float)> damageFeedback;
        std::function<void(const CombatFeedback&)> combatFeedback;
        std::function<void(const DamageOutcome&)> defenseFeedback;
    } hooks;

    void reset();
    void beginTick(const Player&, const DimensionSimulation&, const FishingView&);
    void commitPose(glm::dvec3 position);
    void invalidatePose() { hasPose = false; }
    glm::dvec3 cameraOffset(glm::dvec3 position, double alpha) const;
    void interpolateEntities(const DimensionSimulation&, glm::dvec3 position, double alpha, bool paused) const;

    const Player& player(bool suspended, const Player& live) const { return suspended ? scene->actor : live; }
    const DayNightCycle& daylight(bool suspended, const DayNightCycle& live) const { return suspended ? scene->day : live; }
    const WeatherSystem& weather(bool suspended, const WeatherSystem& live) const { return suspended ? scene->sky : live; }
    const FishingView& fishing(bool suspended, const FishingView& live) const { return suspended ? scene->line : live; }

    void setVisuals(const EnhancedVisualSettings& visuals, VisualQuality quality);
    void update(DimensionSimulation&, glm::dvec3 position, float dt, uint64_t seed);
    void blockBreak(glm::ivec3 position, BlockId block) { particles.emitBlockBreak(position, block); }
    void criticalHit(glm::dvec3 position) { particles.emitCriticalHit(position); }
    void sweepAttack(glm::dvec3 position) { particles.emitSweepAttack(position); }
    bool emitPlugin(const MC_ParticleEmission& e) { return particles.emitPlugin(e); }
    bool emitPlugin(const MC_ParticleInstanceV2& e) { return particles.emitPluginV2(e); }
    const ParticleSystem& particleState() const { return particles; }
    const std::vector<LightningEvent>& lightningState() const { return lightningEvents; }

    void clearEvents();
    void enqueue(const Lan::GameEvent&);
    void presentEvents(DimensionId, glm::dvec3 listener, const SessionFeedback&,
                       uint64_t owner = 0, std::optional<uint64_t> epoch = {});
    void presentFishing(FishingEventKind, glm::dvec3 position, bool self, const SessionFeedback&);
    void presentLightning(glm::dvec3 position, glm::dvec3 listener, const SessionFeedback&, bool replica);
    void presentHostExperience(const Player&, const SessionFeedback&);
    void observeExperience(uint64_t pickups, uint64_t levels, bool initial);
    void presentExperience(const SessionFeedback&);

private:
    struct Scene {
        Player actor;
        DayNightCycle day;
        WeatherSystem sky;
        FishingView line;
    };
    std::unique_ptr<Scene> scene;
    glm::dvec3 previous{0}, current{0};
    bool hasPose = false;
    ParticleSystem particles;
    std::vector<LightningEvent> lightningEvents;
    std::deque<Lan::GameEvent> pending;
    uint64_t observedPickups = 0, observedLevels = 0;
    bool pickupPending = false, levelPending = false;
};
