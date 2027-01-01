#include "app/GameSession.h"
#include "world/WorldRuntime.h"

#include <cmath>

GameSession::CommandResult GameSession::executeCommand(
    const ParsedCommand& command, const Localization& localization,
    RuntimeClock::Tick now) {
    // Finish any suspended authority tick before selecting the active runtime.
    finishPendingTick();
    return CommandExecutor::execute({
        lanJoining, metadata(), player, simulation(), guests, hostIdentity.nickname,
        [this](GameMode mode) { persistence.setMode(mode); },
        [this](GameRuleId rule, GameRuleValue value) {
            persistence.setRule(rule, value);
            if (rule != GameRuleId::DayNightDuration)
                for (auto [id, runtime] : dimensions.ordered())
                    runtime.world.ticks.setGameRules(metadata().gameRules);
        },
        [this, now](glm::dvec3 target) {
            player.teleport(target);
            presentation.invalidatePose();
            // Other LAN actors keep simulating while the local terrain loads.
            if (!world().isGeneratedAt(static_cast<int>(std::floor(target.x)),
                                       static_cast<int>(std::floor(target.z)))) {
                terrainGenerated = false;
                loadingGenerationComplete = false;
                loadingNewWorld = false;
            }
            world().streaming.update(player.getPosition());
            world().streaming.enqueueGeneration();
            worldLoadingStarted = now;
        },
        [this, now](DimensionId target) { return switchDimension(target, now); }
    }, command, localization);
}
