#include "app/GameSession.h"
#include "world/WorldRuntime.h"

#include "Config.h"
#include "plugins/ContentQueries.h"

#include <cmath>
#include <stdexcept>

void GameSession::prepareDimension(DimensionId target) { (void)ensureDimension(target); }

DimensionSimulation& GameSession::ensureDimension(DimensionId target) {
    const auto* previous = dimensions.find(static_cast<size_t>(target));
    const bool observe = hostingLan() && (!previous || !previous->initialized);
    auto& runtime = persistence.prepare(dimensions, target, replicaLodRoot);
    if (observe) replication.observe(runtime.world, target);
    return runtime;
}

bool GameSession::switchDimension(
    DimensionId target, RuntimeClock::Tick loadingStarted) {
    if (lanJoining || !hasWorldStore() || target == dimension || !Plugins::validDimension(target)) return false;
    const auto& state = persistence.state(target);
    std::optional<glm::dvec3> preferred;
    if(state.positioned)preferred=state.playerPosition;
    else if(target==DimensionId::Overworld)preferred=metadata().playerPosition;
    else if(target==DimensionId::Heaven&&metadata().heaven.hasSafePosition)preferred=metadata().heaven.playerPosition;
    const auto landing=dimensionLanding(target,preferred);if(!landing)return false;
    return enterDimension(target,loadingStarted,*landing);
}

bool GameSession::enterDimension(DimensionId target,RuntimeClock::Tick loadingStarted,const glm::dvec3& validatedLanding) {
    if(lanJoining||!hasWorldStore()||target==dimension||!Plugins::validDimension(target))return false;
    entities().dismount(0);
    if (usesInventoryCommands()) hostWindow.close(player, simulation());
    saveMetadata();
    ensureDimension(target);
    dimension = target;
    loadingReason = LoadingReason::Dimension;
    player.bindWorld(world(), &entities());
    persistence.loadPosition(dimension, player, simulation());
    player.setPosition(validatedLanding);
    resetTransientState(false, survivalTicks(), loadingStarted);
    sleepState = SleepVisualState::Awake;
    player.setSleepingVisual(false, 0.0f);
    updateLanInterests();
    world().streaming.update(player.getPosition());
    world().streaming.enqueueGeneration();
    saveMetadata();
    return true;
}

void GameSession::ensureDimensionSafePosition() {
    auto safe = [](const IBlockView& target, const glm::dvec3& position) {
        const int x = static_cast<int>(std::floor(position.x));
        const int y = static_cast<int>(std::floor(position.y));
        const int z = static_cast<int>(std::floor(position.z));
        return Config::isValidWorldY(y) &&
            isFullCollisionBlock(target.getBlock(x, y - 1, z)) &&
            !isFullCollisionBlock(target.getBlock(x, y, z)) &&
            !isFullCollisionBlock(target.getBlock(x, y + 1, z));
    };

    glm::dvec3 candidate = player.getPosition();
    auto& state=persistence.state(dimension);
    if (!safe(world(),candidate)&&state.hasSafePosition) candidate=state.safePlayerPosition;
    if (!safe(world(), candidate)) candidate = player.getPosition();
    if (!safe(world(), candidate)) candidate = world().findSafeSpawn();
    if (!safe(world(), candidate)) {
        // Deterministic generation normally always provides a candidate, but
        // a heavily edited save can remove every nearby island.  A tiny
        // platform is a recoverable player edit and prevents a permanent
        // void loop.
        const int x = 0;
        const int z = 0;
        const int y = 128;
        for (int dx = -1; dx <= 1; ++dx)
            for (int dz = -1; dz <= 1; ++dz)
                world().setBlock(x + dx, y - 1, z + dz, BlockId::STONE);
        candidate = {x + 0.5, y + 0.01, z + 0.5};
    }
    player.setPosition(candidate);
    state.playerPosition=candidate;state.safePlayerPosition=candidate;
    state.safePosition=glm::ivec3(glm::floor(candidate));state.hasSafePosition=true;
    persistence.recordPosition(dimension, player, simulation());
}

DimensionId GameSession::deathDimension(DimensionId source) const {
    const auto& target=Plugins::dimensionContent(source).deathTarget;
    return target.empty()?source:static_cast<DimensionId>(Plugins::resolveDimension(target));
}

std::optional<glm::dvec3> GameSession::dimensionLanding(DimensionId target,std::optional<glm::dvec3> preferred,std::optional<glm::ivec3> bed) {
    auto& destination = ensureDimension(target).world;
    return DimensionManager::landing(destination, destination.streaming, target, metadata().worldSpawn, preferred, bed);
}
