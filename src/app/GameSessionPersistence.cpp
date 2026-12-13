#include "app/GameSession.h"

#include "Config.h"
#include "debug/Log.h"
#include "game/EntityTransferJournal.h"
#include "game/SaveStore.h"
#include "plugins/Runtime.h"

#include <algorithm>
#include <exception>
#include <limits>

SaveStore* GameSession::activeDataStore() const {
    return dimension != DimensionId::Overworld ? simulation().store.get() : saveStore.get();
}

void GameSession::flushDimensions(bool synchronous) {
    if(saveStore && EntityTransferJournal::exists(saveStore->worldDirectory()))return;
    for (auto& runtime : simulations) {
        if (!runtime || !runtime->initialized) continue;
        runtime->entities.beginChunkEntityAutosave();
        runtime->world.beginModifiedChunkAutosave();
        if (synchronous) {
            const bool finishingTick=runtime->world.redstoneTickPending();
            while(runtime->world.redstoneTickPending())runtime->world.tickInteractiveBlocks([&](const glm::ivec3& p){return runtime->entities.arrowTouchesButton(p);},{});
            if(finishingTick)runtime->tickRemainder=std::max(0.f,runtime->tickRemainder-1.f);
            runtime->world.flushDeferredBlockEdits();
            for(const auto& sweep:runtime->world.takePistonSweeps()) {
                runtime->entities.pushPiston(sweep);
                if(&runtime->world==&world())player.pushPiston(sweep);
                for(auto& guest:guests)if(simulations[static_cast<size_t>(guest.second->profile.dimension)].get()==runtime.get())guest.second->player.pushPiston(sweep);
            }
            for(const auto& drop:runtime->world.takeSupportDrops())runtime->entities.spawnItem(glm::dvec3(drop.first)+glm::dvec3(.5),drop.second);
            for(const auto& p:runtime->world.takeTntIgnitions())runtime->entities.primeTnt(p,4,false);
            runtime->entities.flushChunkEntities(std::numeric_limits<size_t>::max(), true);
            runtime->world.beginModifiedChunkAutosave();
            while(!runtime->world.flushModifiedChunks()){}
        }
    }
}

void GameSession::detachSaveStore() {
    closeLanRoom();
    closeReplica();
    portalStates.clear();
    pendingRespawn = false;
    player.clearPluginCooldowns();
    // Drain pending generation/cache/entity I/O before destroying either store.
    for (auto& runtime : simulations) {
        if (!runtime) continue;
        runtime->world.resetForNewSeed(worldMetadata.seed, worldMetadata.worldType,DimensionId::Overworld,worldMetadata.generation[0]);
        runtime->world.setSaveStore(nullptr);
        runtime->entities.clear();
        runtime->entities.setSaveStore(nullptr);
        runtime->initialized = false;
        runtime->store.reset();
    }
    dimension = DimensionId::Overworld;
    player.bindWorld(world(), &entities());
    player.setAuthority(true);
    simulations.resize(1);simulations.resize(2);
    saveStore.reset();
    updateLanInterests();
}

void GameSession::saveActiveDimensionState() {
    auto& state=worldMetadata.dimensions[static_cast<uint32_t>(dimension)];
    state.playerPosition=player.getPosition();state.positioned=true;state.worldTicks=survivalTicks();state.dayPhase=dayNightCycle().phase();state.weather=weather().saveState();
    if(!entities().riding(0)&&player.onGround()&&player.getPosition().y>=Config::WORLD_MIN_Y){state.safePlayerPosition=player.getPosition();state.safePosition=glm::ivec3(glm::floor(player.getPosition()));state.hasSafePosition=true;}
    if(entities().riding(0))state.playerPosition=state.hasSafePosition?state.safePlayerPosition:
        world().generator().sampleDimensionSpawn().value_or(glm::dvec3(worldMetadata.worldSpawn)+glm::dvec3(.5,.01,.5));
    if (dimension == DimensionId::Overworld) {
        worldMetadata.playerPosition = state.playerPosition;
        worldMetadata.worldTicks = survivalTicks();
        worldMetadata.overworldDayPhase = dayNightCycle().phase();
    } else if(dimension==DimensionId::Heaven) {
        worldMetadata.heaven.playerPosition = player.getPosition();
        worldMetadata.heaven.worldTicks = survivalTicks();
        worldMetadata.heaven.dayPhase = dayNightCycle().phase();
        if (state.hasSafePosition) {
            worldMetadata.heaven.safePosition = state.safePosition;
            worldMetadata.heaven.hasSafePosition = true;
        }
    }
    worldMetadata.activeDimension = dimension;
}

void GameSession::loadActiveDimensionState() {
    if(static_cast<uint32_t>(dimension)>=2) {
        const auto& state=worldMetadata.dimensions[static_cast<uint32_t>(dimension)];
        player.setPosition(state.playerPosition);return;
    }
    if (dimension == DimensionId::Overworld) {
        player.setPosition(worldMetadata.playerPosition);
    } else {
        glm::dvec3 position = worldMetadata.heaven.playerPosition;
        if (position.y < static_cast<double>(Config::WORLD_MIN_Y)) {
            if (worldMetadata.heaven.hasSafePosition) {
                const glm::ivec3& safe = worldMetadata.heaven.safePosition;
                position = {safe.x + 0.5, safe.y + 0.01, safe.z + 0.5};
            } else {
                position = world().findSafeSpawn();
            }
            worldMetadata.heaven.playerPosition = position;
        }
        player.setPosition(position);
    }
}

void GameSession::updateSaveMetadata() {
    saveActiveDimensionState();
    worldMetadata.inventory = player.inventory();
    worldMetadata.heldItems[0] = hostWindow.cursor();
    for (size_t i = 0; i < 9; ++i) worldMetadata.heldItems[i+1] = hostWindow.crafting()[i];
    for (size_t i = 0; i < 2; ++i) worldMetadata.heldItems[i+10] = hostWindow.workstation ? hostWindow.workstation->chest[i] : hostWindow.recoveredWorkstationInputs[i];
    worldMetadata.health = player.survivalStats().health();
    worldMetadata.hunger = player.survivalStats().hunger();
    worldMetadata.saturation = player.survivalStats().saturation();
    worldMetadata.exhaustion = player.survivalStats().exhaustion();
    worldMetadata.foodTickTimer = player.survivalStats().foodTickTimer();
    worldMetadata.effects=player.statusEffects().active();
    worldMetadata.experience=player.experience(); worldMetadata.enchantmentSeed=player.enchantmentSeed;
    if (simulations[0]->initialized) {
        worldMetadata.worldTicks = simulations[0]->ticks;
        worldMetadata.overworldDayPhase = simulations[0]->daylight.phase();
        worldMetadata.weather = simulations[0]->weather.saveState();
    }
    if (simulations[1] && simulations[1]->initialized) {
        worldMetadata.heaven.worldTicks = simulations[1]->ticks;
        worldMetadata.heaven.dayPhase = simulations[1]->daylight.phase();
    }
    for(size_t id=0;id<simulations.size();++id)if(simulations[id]&&simulations[id]->initialized){auto& state=worldMetadata.dimensions[static_cast<uint32_t>(id)];state.worldTicks=simulations[id]->ticks;state.dayPhase=simulations[id]->daylight.phase();state.weather=simulations[id]->weather.saveState();}
    worldMetadata.entities.clear();
}

void GameSession::requestAutosave(const std::function<void()>& onError) {
    if(saveStore && EntityTransferJournal::exists(saveStore->worldDirectory()))return;
    if (!saveStore || !terrainGenerated || autosavePending) return;
    try {
        updateSaveMetadata();
        for (auto& entry : guests) saveLanPlayer(*entry.second);
        saveStore->saveMetadata(worldMetadata);
        flushDimensions(false);
        autosavePending = false;
        for (const auto& runtime : simulations)
            if (runtime) autosavePending = autosavePending ||
                runtime->world.hasPendingModifiedChunkSaves() ||
                runtime->entities.hasPendingChunkEntitySaves();
        autosaveEntityTurn = true;
    } catch (const std::exception& error) {
        LOG_ERROR("Autosave metadata failed: " << error.what());
        if (onError) onError();
    }
}

void GameSession::advanceAutosave(const std::function<void()>& onError) {
    if(saveStore && EntityTransferJournal::exists(saveStore->worldDirectory()))return;
    if (!autosavePending) return;
    try {
        // One file per call, alternating dimensions and entity/terrain queues.
        bool flushed = false;
        for (size_t offset = 0; offset < simulations.size(); ++offset) {
            const size_t index = (autosaveDimensionCursor + offset) % simulations.size();
            auto& runtime = simulations[index];
            if (!runtime) continue;
            if (autosaveEntityTurn && runtime->entities.hasPendingChunkEntitySaves()) {
                runtime->entities.flushChunkEntities(1);
                flushed = true;
            } else if (runtime->world.hasPendingModifiedChunkSaves()) {
                runtime->world.flushModifiedChunks(1);
                flushed = true;
            } else if (runtime->entities.hasPendingChunkEntitySaves()) {
                runtime->entities.flushChunkEntities(1);
                flushed = true;
            }
            if (flushed) { autosaveDimensionCursor = (index + 1) % simulations.size(); break; }
        }
        autosaveEntityTurn = !autosaveEntityTurn;
        autosavePending = false;
        for (const auto& runtime : simulations)
            if (runtime) autosavePending = autosavePending ||
                runtime->world.hasPendingModifiedChunkSaves() ||
                runtime->entities.hasPendingChunkEntitySaves();
    } catch (const std::exception& error) {
        autosavePending = false;
        LOG_ERROR("Autosave chunk flush failed: " << error.what());
        if (onError) onError();
    }
}

void GameSession::saveNow(const std::function<void()>& onError) {
    if(saveStore && EntityTransferJournal::exists(saveStore->worldDirectory()))return;
    if (!Plugins::runtimeFault().empty()) return;
    if (!saveStore || (!terrainGenerated && !hostingLan())) return;
    try {
        updateSaveMetadata();
        flushDimensions(true);
        for (auto& entry : guests) saveLanPlayer(*entry.second);
        saveActiveDimensionState();updateSaveMetadata();
        saveStore->saveMetadata(worldMetadata);
        autosavePending = false;
    } catch (const std::exception& error) {
        LOG_ERROR("Could not save world: " << error.what());
        if (onError) onError();
    }
}
