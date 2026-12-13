#include "app/GameSession.h"

#include "Config.h"
#include "game/DimensionRules.h"
#include "game/SaveStore.h"
#include "game/SurvivalSession.h"
#include "plugins/ContentQueries.h"
#include "world/WorldGenContext.h"

#include <optional>

void GameSession::setDimensionBedSpawn(const glm::ivec3& bed) {
    if(dimension==DimensionId::Overworld)worldMetadata.dimensions[static_cast<uint32_t>(DimensionId::Nether)].anchorSpawn.reset();
    worldMetadata.dimensions[static_cast<uint32_t>(dimension)].bedSpawn=bed;
    if (dimension == DimensionId::Overworld) worldMetadata.bedSpawn = bed;
}

GameSession::RestInteraction GameSession::interactRestBlock(const glm::ivec3& position) {
    if (lanJoining || playerDead || player.isSpectator()) return RestInteraction::Blocked;
    const auto block = world().getBlock(position.x, position.y, position.z);
    if (respawnAnchorCharge(block) >= 0) {
        useRespawnAnchor(0, position);
        return RestInteraction::Handled;
    }
    if (isBed(block) && dimensionRules(dimension).bedsExplode) {
        explodeRestBlock(dimension, position);
        return RestInteraction::Handled;
    }
    const auto foot = world().validBedFoot(position);
    if (!foot) return RestInteraction::Blocked;
    if (!isNight()) {
        setDimensionBedSpawn(*foot);
        return RestInteraction::SpawnSet;
    }
    if (!beginSleepAtBed(*foot)) return RestInteraction::Blocked;
    setDimensionBedSpawn(*foot);
    return RestInteraction::Sleeping;
}

bool GameSession::beginSleepAtBed(const glm::ivec3& bed) {
    if (lanJoining || sleepState != SleepVisualState::Awake || playerDead) return false;
    const auto foot = world().validBedFoot(bed);
    if (!foot || !dayNightCycle().isNight()) return false;
    if (entities().hasHostileNear(glm::vec3(*foot), 8.0f))
        return false;

    if (hostingLan()) for (const auto& entry : guests)
        if (entry.second->profile.dimension == dimension && entry.second->sleep != 0 && entry.second->bed == *foot) return false;
    hostWantsMorning = false;
    fishing.cancel();
    sleepBed = *foot;
    BedPart part = BedPart::Foot;
    BedDirection direction = BedDirection::North;
    decodeBed(world().getBlock(foot->x, foot->y, foot->z), part, direction);
    sleepFacingDirection = glm::vec3(bedDirectionOffset(direction));
    const float bedHeight = blockCollisionHeight(
        world().getBlock(foot->x, foot->y, foot->z));
    player.setPosition(glm::dvec3(
        foot->x + 0.5, foot->y + bedHeight + 0.01, foot->z + 0.5));
    sleepState = SleepVisualState::Entering;
    sleepProgress = 0.0f;
    player.setSleepingVisual(true, 0.0f);
    player.cancelBowCharge();
    return true;
}

void GameSession::finishSleep(const Feedback& /*feedback*/) {
    hostWantsMorning = false;
    if (sleepState == SleepVisualState::Awake) return;
    sleepState = SleepVisualState::Leaving;
    sleepProgress = 0.0f;
    player.setSleepingVisual(true, 1.0f);
    player.cancelBowCharge();
}

void GameSession::chooseSleepAction(
    SleepAction action, RuntimeClock::Tick /*loadingStarted*/,
    const Feedback& feedback) {
    if (lanJoining) {
        Lan::GameAction command; command.kind = Lan::ActionKind::SleepChoice;
        command.inventory.argument = static_cast<uint16_t>(action); queueReplicaAction(command); return;
    }
    if (sleepState != SleepVisualState::Choosing &&
        sleepState != SleepVisualState::Entering)
        return;
    if(action==SleepAction::BedTravel)return;
    if (action == SleepAction::SleepUntilMorning) {
        if (hostingLan()) { hostWantsMorning = true; (void)trySkipLanNight(dimension); return; }
        if (worldMetadata.gameRules.integer(GameRuleId::PlayersSleepingPercentage) > 100) {
            finishSleep(feedback);
            return;
        }
        if (worldMetadata.gameRules.boolean(GameRuleId::AdvanceTime)) dayNightCycle().resetMorning();
        if (Plugins::dimensionContent(dimension).weather==MC_WEATHER_NORMAL && worldMetadata.gameRules.boolean(GameRuleId::AdvanceWeather))
            weather().setWeather(WeatherType::Clear);
    }
    finishSleep(feedback);
}

void GameSession::chooseBedTravel(const std::string& key,RuntimeClock::Tick now,const Feedback& feedback) {
    const auto found=Plugins::content().extensions.bedTravel.find(key);
    if(found==Plugins::content().extensions.bedTravel.end()||found->second.source!=static_cast<uint32_t>(dimension)||
       !Plugins::validDimension(found->second.target)||(sleepState!=SleepVisualState::Choosing&&sleepState!=SleepVisualState::Entering))return;
    if(lanJoining) {
        Lan::GameAction action;action.kind=Lan::ActionKind::SleepChoice;action.inventory.argument=static_cast<uint16_t>(SleepAction::BedTravel);
        action.command=key;queueReplicaAction(action);return;
    }
    const auto target=static_cast<DimensionId>(found->second.target);finishSleep(feedback);
    if(switchDimension(target,now)&&feedback.dimensionLoading)feedback.dimensionLoading();
}

void GameSession::cancelSleep(const Feedback& feedback) {
    if (lanJoining) { chooseSleepAction(SleepAction::LeaveBed, 0, feedback); return; }
    if (sleepState == SleepVisualState::Awake) return;
    finishSleep(feedback);
}

bool GameSession::handleVoidFall(
    RuntimeClock::Tick loadingStarted, const Feedback& feedback) {
    const auto source=dimension;const auto& definition=Plugins::dimensionContent(source);
    if(definition.voidTarget.empty()||player.getPosition().y>=Config::WORLD_MIN_Y-2)return false;
    const auto target=static_cast<DimensionId>(Plugins::resolveDimension(definition.voidTarget));
    auto& sourceState=worldMetadata.dimensions[static_cast<uint32_t>(source)];
    if(source==DimensionId::Heaven&&worldMetadata.heaven.hasSafePosition&&sourceState.safePosition!=worldMetadata.heaven.safePosition){sourceState.safePosition=worldMetadata.heaven.safePosition;sourceState.safePlayerPosition=glm::dvec3(sourceState.safePosition)+glm::dvec3(.5,.01,.5);sourceState.hasSafePosition=true;}
    auto& targetState=worldMetadata.dimensions[static_cast<uint32_t>(target)];
    std::optional<glm::dvec3> preferred;
    if(targetState.hasSafePosition)preferred=targetState.safePlayerPosition;
    const auto landing=dimensionLanding(target,preferred);if(!landing)return false;
    if(target!=source&&!enterDimension(target,loadingStarted,*landing))return false;
    player.setPosition(*landing);
    if(sourceState.hasSafePosition)sourceState.playerPosition=sourceState.safePlayerPosition;
    if(source==DimensionId::Heaven)worldMetadata.heaven.playerPosition=sourceState.playerPosition;
    if(target==source)resetTransientState(false,survivalTicks(),loadingStarted);
    world().update(player.getPosition());world().enqueueGeneration();updateSaveMetadata();
    if(saveStore)saveStore->saveMetadata(worldMetadata);
    if(feedback.dimensionLoading)feedback.dimensionLoading();
    if(feedback.sleepEnded)feedback.sleepEnded();
    return true;
}

void GameSession::beginPlayerDeath() {
    if (usesInventoryCommands()) closeAuthorityWindow(player, simulation(), hostWindow, hostWindowView);
    fishing.cancel();
    playerDead = true;
    const glm::vec3 deathPosition = glm::vec3(
        player.getPosition() + glm::dvec3(0.0, 0.5, 0.0));
    if (!worldMetadata.gameRules.boolean(GameRuleId::KeepInventory)) {
        entities().spawnExperience(player.getPosition(),player.experience().deathDrop());
        player.experience().clear();
    }
    if (!worldMetadata.gameRules.boolean(GameRuleId::KeepInventory))
        for (const auto& stack : takeDeathDrops(player.inventory()))
            entities().spawnItem(deathPosition, stack);
}

void GameSession::respawn(RuntimeClock::Tick loadingStarted) {
    if (lanJoining) { Lan::GameAction action; action.kind = Lan::ActionKind::Respawn; queueReplicaAction(action); return; }
    const auto source=dimension;
    auto& anchor=worldMetadata.dimensions[static_cast<uint32_t>(DimensionId::Nether)].anchorSpawn;
    if(anchor&&(source==DimensionId::Overworld||source==DimensionId::Nether)) {
        pendingRespawn=true;
        const auto landing=consumeAnchorRespawn(*anchor);
        if(landing.status==AnchorRespawnStatus::Pending)return;
        pendingRespawn=false;
        if(landing.status==AnchorRespawnStatus::Ready) {
            if(dimension!=DimensionId::Nether&&!enterDimension(DimensionId::Nether,loadingStarted,landing.position))return;
            player.setPosition(landing.position);player.survivalStats().resetAfterRespawn();player.statusEffects().clear();player.extinguish();player.resetDamageImmunity();
            resetTransientState(false,survivalTicks(),loadingStarted);updateLanInterests();world().update(landing.position);world().enqueueGeneration();updateSaveMetadata();if(saveStore)saveStore->saveMetadata(worldMetadata);return;
        }
        anchor.reset();
    }
    pendingRespawn=false;
    updateLanInterests();
    const auto target=deathDimension(source);
    if(target!=DimensionId::Overworld) {
        const auto bed=worldMetadata.dimensions[static_cast<uint32_t>(target)].bedSpawn;
        const auto landing=dimensionLanding(target,{},bed);if(!landing)return;
        if(target!=dimension&&!enterDimension(target,loadingStarted,*landing))return;
        player.setPosition(*landing);player.survivalStats().resetAfterRespawn();player.statusEffects().clear();player.extinguish();player.resetDamageImmunity();
        resetTransientState(false,survivalTicks(),loadingStarted);world().update(*landing);world().enqueueGeneration();updateSaveMetadata();if(saveStore)saveStore->saveMetadata(worldMetadata);return;
    }
    const bool returning = source!=DimensionId::Overworld;
    if (returning&&!switchDimension(target, loadingStarted))return;
    const std::optional<glm::ivec3> validBed = returning
        ? loadValidOverworldBed()
        : (worldMetadata.bedSpawn
            ? world().validBedFoot(*worldMetadata.bedSpawn) : std::nullopt);
    const bool bedValid = validBed.has_value();
    glm::ivec3 spawn = chooseRespawnPosition(worldMetadata.worldSpawn, validBed, bedValid);
    if (!bedValid) {
        const int64_t radius = worldMetadata.gameRules.integer(GameRuleId::RespawnRadius);
        const uint64_t width = static_cast<uint64_t>(radius * 2 + 1);
        for (int attempt = 0; radius > 0 && attempt < 16; ++attempt) {
            const uint64_t hash = WorldGenContext::hashPosition(worldMetadata.seed ^ survivalTicks(),
                worldMetadata.worldSpawn.x, attempt, worldMetadata.worldSpawn.z);
            const int64_t x = static_cast<int64_t>(spawn.x) + static_cast<int64_t>(hash % width) - radius;
            const int64_t z = static_cast<int64_t>(spawn.z) + static_cast<int64_t>((hash >> 32) % width) - radius;
            if (x < INT32_MIN || x > INT32_MAX || z < INT32_MIN || z > INT32_MAX) continue;
            if (!world().getLoadedBlock(static_cast<int>(x), spawn.y, static_cast<int>(z))) continue;
            const int y = world().getSurfaceY(static_cast<int>(x), static_cast<int>(z));
            if (!Config::isValidWorldY(y + 2)) continue;
            const BlockId ground = world().getBlock(static_cast<int>(x), y, static_cast<int>(z));
            if (!isFullCollisionBlock(ground) || isFluid(ground) || ground == BlockId::FIRE ||
                world().getBlock(static_cast<int>(x), y + 1, static_cast<int>(z)) != BlockId::AIR ||
                world().getBlock(static_cast<int>(x), y + 2, static_cast<int>(z)) != BlockId::AIR) continue;
            spawn = {static_cast<int>(x), y, static_cast<int>(z)};
            break;
        }
    }
    const float spawnHeight = bedValid
        ? blockCollisionHeight(world().getBlock(spawn.x, spawn.y, spawn.z)) + 0.001f
        : 1.01f;
    player.setPosition(glm::vec3(spawn) + glm::vec3(0.5f, spawnHeight, 0.5f));
    player.survivalStats().resetAfterRespawn();player.statusEffects().clear();
    player.extinguish();
    player.resetDamageImmunity();
    world().update(player.getPosition());
    world().enqueueGeneration();
    world().waitForInitialGeneration(150);
    world().processCompletedGenerations();
    playerDead = false;
    player.setSleepingVisual(false, 0.0f);
}

std::optional<glm::ivec3> GameSession::loadValidOverworldBed() {
    if (dimension != DimensionId::Overworld || !worldMetadata.bedSpawn)
        return std::nullopt;
    const glm::ivec3 requested = *worldMetadata.bedSpawn;
    // A dimension switch starts the normal target stream around the saved
    // position, not necessarily around the bed. Ensure the bed's chunk and
    // its persisted two-block state are available before validating it.
    world().update(glm::dvec3(requested), Config::LOADING_CHUNK_LOADS_PER_FRAME);
    world().enqueueGeneration();
    // Cache hits become generated only when their main-thread completion is
    // consumed, so give both the I/O lane and the generation lane a few
    // bounded chances before falling back to the world spawn.
    for (int attempt = 0; attempt < 5; ++attempt) {
        world().waitForInitialGeneration(250);
        world().processCompletedGenerations(false);
        if (const auto foot = world().validBedFoot(requested)) return foot;
        world().enqueueGeneration();
    }
    return std::nullopt;
}
