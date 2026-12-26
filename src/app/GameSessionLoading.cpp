#include "app/GameSession.h"

#include "Config.h"
#include "debug/Log.h"
#include "game/EntityTransferJournal.h"
#include "game/SaveStore.h"
#include "player/PluginLanding.h"
#include "plugins/Runtime.h"
#include "renderer/GameRenderer.h"
#include "world/WorldGenContext.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <stdexcept>
#include <utility>

void GameSession::useBenchmarkCatalog(const std::filesystem::path& root) {
    if (saveStore || hostingLan() || joiningLan()) throw std::logic_error("Active session");
    worldCatalog=WorldCatalog(root);
}

void GameSession::benchmarkStep(int scenario,int scale,uint64_t step,glm::dvec3 origin) {
    if (!terrainGenerated || tickInProgress()) return;
    const int x=int(std::floor(origin.x)), y=int(origin.y)+5, z=int(std::floor(origin.z));
    const auto red=[](Redstone::NativeBlock slot) {
        return BlockId(unsigned(BlockId::REDSTONE_FIRST)+unsigned(slot));
    };
    const float yaw=scenario==2?90.f:(scenario==3||scenario==7?float(step%360):0.f);
    player.setOrientation(yaw,scenario>=4 && scenario<=6?22.f:-18.f);
    if(scenario==2)player.followMount(origin+glm::dvec3(double(step)*1.5,36,0));
    if(scenario==4 && step==0) {
        for(int i=0;i<24*scale;++i) {
            const int a=x+i%12-6,b=z+i/12+4;
            world().setBlock(a,y,b,BlockId::STONE);
            entities().spawnMob(EntityType::Villager,{a+.5,y+1.,b+.5});
        }
    }
    if(scenario==5 || scenario==6 || (scenario==7 && step%20==0)) {
        const int count=(scenario==5?4:16)*scale;
        for(int i=0;i<count;++i) {
            const int a=x+(i%8)*2-8,b=z+(i/8)*2+4;
            if(scenario==5) {
                if(!step) {
                    world().setBlock(a+1,y,b,red(Redstone::NativeBlock::REDSTONE_LAMP_FIRST));
                    world().setBlock(a,y+2,b+1,BlockId::WATER);
                }
                world().setBlock(a,y,b,step%2?BlockId::AIR:red(Redstone::NativeBlock::REDSTONE_BLOCK));
            } else {
                const auto phase=scenario==7?step/20:step;
                world().setBlock(a,y,b,phase%2?BlockId::AIR:BlockId::STONE);
            }
        }
    }
}

GameSession::LoadingSnapshot GameSession::loadingSnapshot() const {
    if (pendingRespawn && simulations.size() > 2 && simulations[2]) {
        const auto progress = simulations[2]->world.generationProgress();
        const float fraction = progress.total == 0 ? 0.f :
            static_cast<float>(progress.completed) / static_cast<float>(progress.total);
        const bool lod = simulations[2]->world.lodEnabled();
        return {progress, fraction / (lod ? 3.f : 2.f), LoadingPhase::Chunks,
                fraction, false, LoadingReason::Dimension, lod, 0.f};
    }
    const StreamingProgress progress = loadingGenerationComplete
        ? world().loadingProgress() : world().generationProgress();
    const float chunkFraction = progress.total == 0 ? 0.0f :
        static_cast<float>(progress.completed) /
        static_cast<float>(progress.total);
    const bool lod = world().lodEnabled();
    const float lodFraction = lod && loadingGenerationComplete ? world().lodCoverageFraction() : 0.f;
    LoadingPhase phase = loadingGenerationComplete
        ? LoadingPhase::PreparingChunks : LoadingPhase::Chunks;
    if (loadingGenerationComplete && progress.total > 0 &&
        progress.completed == progress.total && world().lodEnabled())
        phase = LoadingPhase::DistantTerrain;
    // The UI shows each counter separately. Keep a normalized summary for diagnostics.
    const float completed = loadingGenerationComplete ? 1.f + chunkFraction + lodFraction : chunkFraction;
    return {progress, completed / (lod ? 3.f : 2.f), phase,
            phase == LoadingPhase::DistantTerrain ? lodFraction : chunkFraction,
            loadingNewWorld, loadingReason, lod, lodFraction};
}

std::unique_ptr<WorldRecovery> GameSession::beginWorldRecovery(const std::string& id,const std::string& token,bool keepBackup) const {
    if(saveStore || terrainGenerated || lanJoining || hostingLan())throw std::runtime_error("Cannot recover an active world");
    return std::make_unique<WorldRecovery>(worldCatalog.open(id).worldDirectory(),token,keepBackup);
}

std::vector<WorldSummary> GameSession::listWorlds() const {
    return worldCatalog.list();
}

std::string GameSession::createWorld(const std::string& name, uint64_t seed,
                                     GameMode mode, Difficulty difficulty,
                                     bool cheats, WorldType type) {
    if(!Plugins::runtimeFault().empty())throw std::runtime_error(Plugins::runtimeFault());
    return worldCatalog.create(name, seed, mode, difficulty, cheats, type,creationGeneration);
}

bool GameSession::deleteWorld(const std::string& id) {
    return worldCatalog.deleteWorld(id);
}

void GameSession::leaveWorld() {
    if (Plugins::runtimeFault().empty()) finishPendingTick();
    closeLanRoom();
    if (terrainGenerated) { const Plugins::ActorScope scope(pluginContext());auto e=Plugins::event(MC_WORLD_CLOSE);Plugins::dispatch(e); }
    if (!Plugins::runtimeFault().empty()) { abortPluginWorld(); return; }
    if (terrainGenerated || saveStore) {
        saveActiveDimensionState();
        updateSaveMetadata();
        if (saveStore && !EntityTransferJournal::exists(saveStore->worldDirectory())) {
            captureSave();
            finishSave();
        }
    }
    fishing.cancel(); fishingFeedback.clear();
    detachSaveStore();
    terrainGenerated = false;
    dimension = DimensionId::Overworld;
    loadingReason = LoadingReason::World;
    sleepState = SleepVisualState::Awake;
    player.setSleepingVisual(false, 0.0f);
}

GameMode GameSession::startWorld(
    const std::string& worldId, bool newWorld,
    RuntimeClock::Tick loadingStarted) {
    if(!Plugins::runtimeFault().empty())throw std::runtime_error(Plugins::runtimeFault());
    if (saveStore) detachSaveStore();
    portalStates.clear();
    player.clearPluginCooldowns();
    auto selectedStore = std::make_unique<SaveStore>(worldCatalog.open(worldId));
    auto selectedMetadata = selectedStore->loadMetadata();
    selectedStore->validatePluginFiles();
    if (!WorldGenContext::canLoadGeneration(selectedMetadata.generationVersion))
        throw std::runtime_error("World generation version is incompatible");
    EntityTransferJournal::recover(selectedStore->worldDirectory());
    saveStore = std::move(selectedStore);
    worldMetadata = std::move(selectedMetadata);
    dimension = newWorld ? DimensionId::Overworld : worldMetadata.activeDimension;
    ensureDimension(dimension);
    player.bindWorld(world(), &entities());
    loadingReason = dimension != DimensionId::Overworld
        ? LoadingReason::Dimension : LoadingReason::World;
    const GameMode mode = worldMetadata.gameMode;
    player.configureRules(mode, worldMetadata.difficulty);
    player.inventory() = worldMetadata.inventory;
    std::array<ItemStack,9> craftingHeld{}; for (size_t i = 0; i < 9; ++i) craftingHeld[i] = worldMetadata.heldItems[i+1];
    hostWindow.restoreHeld(worldMetadata.heldItems[0],craftingHeld);
    for (size_t i = 0; i < 2; ++i) hostWindow.recoveredWorkstationInputs[i] = worldMetadata.heldItems[i+10];
    player.survivalStats().set(
        worldMetadata.health, worldMetadata.hunger,
        worldMetadata.saturation, worldMetadata.exhaustion,
        worldMetadata.foodTickTimer);
    player.experience()=worldMetadata.experience; player.enchantmentSeed=worldMetadata.enchantmentSeed;
    observedExperiencePickups=player.experiencePickups();observedExperienceLevelSounds=player.experienceLevelSounds();
    player.statusEffects().restore(worldMetadata.effects);
    LOG_INFO("Loading world with seed " << worldMetadata.seed);
    loadActiveDimensionState();
    if(static_cast<uint32_t>(dimension)>=2){const auto landing=dimensionLanding(dimension,player.getPosition());if(!landing)throw std::runtime_error("Dimension has no safe landing");player.setPosition(*landing);}
    if (dimension != DimensionId::Overworld && !worldMetadata.dimensions[static_cast<uint32_t>(dimension)].hasSafePosition) {
        const glm::dvec3 spawn = world().findSafeSpawn();
        player.setPosition(spawn);
        worldMetadata.dimensions[static_cast<uint32_t>(dimension)].playerPosition = spawn;
    }
    resetTransientState(
        newWorld, survivalTicks(), loadingStarted);
    loadingRecoverySpawn=!newWorld&&dimension==DimensionId::Overworld&&std::filesystem::exists(saveStore->worldDirectory()/SaveStore::RECOVERY_SPAWN_MARKER);
    if (!newWorld && !loadingRecoverySpawn) {
        const auto& state=worldMetadata.hostSimulation;
        player.restoreSimulation(state);
        fishing.restore(state.fishing);
        fishingSlot=state.fishing.slot;
        fishingRodDamage=state.fishing.rodDamage;
        validateFishingRod();
        portalStates[0]={state.portalInside,state.portalCooldown,state.portalRetry};
    }
    if (newWorld) {
        worldMetadata.activeDimension = dimension;
        const glm::dvec3 spawn = world().findSafeSpawn();
        player.setPosition(spawn);
        worldMetadata.playerPosition = spawn;
        worldMetadata.worldSpawn = glm::ivec3(
            static_cast<int>(std::floor(spawn.x)),
            static_cast<int>(std::floor(spawn.y)),
            static_cast<int>(std::floor(spawn.z)));
    }
    updateLanInterests();
    world().update(player.getPosition());
    world().enqueueGeneration(true);
    return mode;
}

void GameSession::recoverPlayerSpawn() {
    const int px = static_cast<int>(std::floor(player.getPosition().x));
    const int pz = static_cast<int>(std::floor(player.getPosition().z));
    // Missing terrain cannot establish that the spawn column is empty.
    if(world().chunkState(World::worldToChunkX(px),World::worldToChunkZ(pz))!=World::QueryState::Known)
        return;
    for (int wy = Config::WORLD_MAX_Y - 1; wy >= Config::WORLD_MIN_Y; --wy) {
        const BlockId id = world().getBlock(px, wy, pz);
        if (!getBlockProps(id).solid) continue;
        auto position = player.getPosition();
        position.y = static_cast<float>(wy + 1) + 0.01f;
        player.setPosition(position);
        LOG_INFO("Spawn: ground at y=" << wy << ", player at y=" << position.y);
        return;
    }
    LOG_INFO("No ground found at spawn, creating platform");
    auto platform=world().beginBlockEditBatch();
    for (int y = Config::SEA_LEVEL - 4; y <= Config::SEA_LEVEL - 1; ++y)
        platform.setBlock({px,y,pz},BlockId::STONE);
    platform.setBlock({px,Config::SEA_LEVEL,pz},BlockId::GRASS);
    if(!platform.commit())throw std::runtime_error("Spawn platform is unavailable");
    auto position = player.getPosition();
    position.y = Config::SEA_LEVEL + 1.01f;
    player.setPosition(position);
}

bool GameSession::advanceLoading(
    IGameRenderer* renderer, RuntimeClock::Tick now) {
    if (pendingRespawn) {
        respawn(now);
        if (pendingRespawn) return false;
    }
    if (lanJoining && !lanWorldReady()) return false;
    if (lanJoining) {
        for (const auto* chunk : world().getActiveChunks())
            if (!replicaRevisions.count({dimension, chunk->cx, chunk->cz})) return false;
    }
    // Overlap the first simulation ring with visible mesh preparation.
    // A zero-radius request explicitly prepares only the spawn column.
    const bool prepareSimulation = loadingGenerationComplete && Config::RENDER_DISTANCE > 0 &&
        !lanJoining && !hostingLan() && !player.isSpectator() && world().hasGenerationWorkers() &&
        services.simulationDistance > Config::RENDER_DISTANCE;
    world().update(player.getPosition(), Config::LOADING_CHUNK_LOADS_PER_FRAME,
                   glm::dvec3(player.velocity()), prepareSimulation ? services.simulationDistance : -1);
    // A validated spawn/safe-position correction can move the streaming
    // center after generation first reaches 100%. Keep feeding cache reads
    // and generation during the preparation phase so the newly exposed edge
    // of that target cannot remain permanently requested.
    world().enqueueGeneration(true);
    if (!loadingGenerationComplete) {
        world().processCompletedGenerations(false);
        const auto generation = world().generationProgress();
        if (world().streamingTargetReady() && generation.total > 0 &&
            generation.completed == generation.total && (hostingLan() || threadPool.idle())) {
            // A worker can finish between polling and the progress read.
            // Require the main-thread handoff before saving or probing spawn.
            world().processCompletedGenerations(false);
            const auto& active=world().getActiveChunks();
            if(std::any_of(active.begin(),active.end(),[&](const Chunk* chunk) {
                return world().chunkState(chunk->cx,chunk->cz)!=World::QueryState::Known;
            }))return false;
            if (loadingNewWorld) {
                world().persistGeneratedChunks();
                recoverPlayerSpawn();
                const auto position = player.getPosition();
                worldMetadata.playerPosition = position;
                worldMetadata.worldSpawn = glm::ivec3(
                    static_cast<int>(std::floor(position.x)),
                    static_cast<int>(std::floor(position.y)),
                    static_cast<int>(std::floor(position.z)));
                worldMetadata.worldTicks = survivalTicks();
                worldMetadata.weather = weather().saveState();
                saveStore->saveMetadata(worldMetadata);
            }
            if(loadingRecoverySpawn && !lanJoining) {
                auto candidate=player.getPosition();
                if(!pluginSafeLanding(world(),candidate)) {
                    const int x=static_cast<int>(std::floor(candidate.x)),z=static_cast<int>(std::floor(candidate.z));
                    bool found=false;
                    for(int y=Config::WORLD_MAX_Y-3;y>Config::WORLD_MIN_Y;++y) {
                        candidate={x+.5,y+.01,z+.5};
                        if(pluginSafeLanding(world(),candidate)){found=true;break;}
                    }
                    if(!found) {
                        const int y=std::clamp(worldMetadata.worldSpawn.y,Config::WORLD_MIN_Y+1,Config::WORLD_MAX_Y-3);
                        auto landing=world().beginBlockEditBatch();
                        landing.setBlock({x,y-1,z},BlockId::STONE);
                        landing.setBlock({x,y,z},BlockId::AIR);
                        landing.setBlock({x,y+1,z},BlockId::AIR);
                        if(!landing.commit())throw std::runtime_error("Recovery landing is unavailable");
                        candidate={x+.5,y+.01,z+.5};
                    }
                    player.setPosition(candidate);
                }
                updateSaveMetadata();world().beginModifiedChunkAutosave();world().flushModifiedChunks();
                saveStore->saveMetadata(worldMetadata);
                std::filesystem::remove(saveStore->worldDirectory()/SaveStore::RECOVERY_SPAWN_MARKER);
                loadingRecoverySpawn=false;
            }
            if (dimension != DimensionId::Overworld && !lanJoining) {
                ensureDimensionSafePosition();
                updateSaveMetadata();
                if (saveStore) saveStore->saveMetadata(worldMetadata);
            }
            loadingGenerationComplete = true;
        }
    }
    if (loadingGenerationComplete) {
        // The final generation completions can arrive between the unbounded
        // poll above and its completion check. Their lighting handoff is
        // budgeted and may span multiple frames, so keep consuming the queue
        // throughout the preparation phase instead of assuming one pass was
        // sufficient.
        world().processCompletedGenerations(
            true, Config::LOADING_MAIN_BUDGET_MS);
        world().enqueueMeshBuilds(Config::LOADING_MESH_TASKS_IN_FLIGHT);
        world().processCompletedMeshes(
            renderer, Config::LOADING_MESH_UPLOADS_PER_FRAME,
            Config::LOADING_MESH_UPLOAD_BYTES_PER_FRAME);
        // Coverage opens the loading gate. Exact-cache extraction and stale
        // mesh refinements resume in updatePlaying; continuously feeding them
        // here keeps the shared worker pool busy even after coverage is 100%.
        world().updateLod(player.getPosition(), false);
        world().processCompletedLod(renderer, false);
    } else if (!world().streamingTargetReady()) {
        // A previous visit can leave a finished prefetch awaiting the main
        // thread. Retirement waits for meshInProgress to clear, so deferring
        // this handoff until after generation would block the gate itself.
        world().processCompletedMeshes(
            renderer, Config::LOADING_MESH_UPLOADS_PER_FRAME,
            Config::LOADING_MESH_UPLOAD_BYTES_PER_FRAME);
    }
    const auto progress = world().loadingProgress();
    if (!loadingGenerationComplete || !world().streamingTargetReady() ||
        progress.total == 0 || progress.completed != progress.total ||
        (!hostingLan() && !threadPool.idle()) || !world().lodCoverageReady())
        return false;

    terrainGenerated = true;
    { const Plugins::ActorScope scope(pluginContext());auto e=Plugins::event(MC_WORLD_READY);Plugins::dispatch(e); }
    const float seconds = static_cast<float>(RuntimeClock::seconds(
        RuntimeClock::elapsed(worldLoadingStarted, now)));
    LOG_INFO("World render target loaded in " << seconds << "s ("
             << progress.total << " chunks)");
    LOG_INFO("WASD=move | Mouse=look | Space=jump | Ctrl=sprint");
    LOG_INFO("Left-click=break | Right-click=place | ESC=pause");
    return true;
}

void GameSession::resetTransientState(
    bool newWorld, uint64_t worldTicks,
    RuntimeClock::Tick loadingStarted) {
    terrainGenerated = false;
    loadingNewWorld = newWorld;
    loadingRecoverySpawn = false;
    loadingGenerationComplete = false;
    worldLoadingStarted = loadingStarted;
    autosaveSeconds = 0.0f;
    finishSave();
    playerDead = false;
    pendingRespawn = false;
    survivalTicks() = worldTicks;
    world().restoreFluidClock(worldTicks);
    tickScheduler = {};
    localInput = {};
    dimensionCursor = 0;
    tickOrigin = {};
    presentation = {};
    lightningEvents.clear();
    particles.clear();
    fishing.reset(worldMetadata.seed ^ worldTicks ^ 0xf1571a9ULL);
    fishingFeedback.clear();
    fishingSlot = -1;
}

void GameSession::abortPluginWorld() {
    const Plugins::ActorScope actor(pluginContext());
    lanHost.close(Plugins::runtimeFault()); guests.clear(); guestProfiles.reset();
    if(lanJoining)closeReplica();
    if(terrainGenerated){auto e=Plugins::event(MC_WORLD_CLOSE);Plugins::dispatch(e);}
    // Discard the live session, draining worker/cache work while its stores are
    // alive. No player state, edited chunks or entities are flushed here.
    world().resetForNewSeed(worldMetadata.seed,worldMetadata.worldType,dimension,worldMetadata.generation[static_cast<size_t>(dimension)]);
    entities().clear();fishing.cancel();detachSaveStore();terrainGenerated=false;
}
