#include "app/SessionPersistence.h"
#include "world/WorldRuntime.h"
#include "app/DimensionManager.h"
#include "app/GuestRegistry.h"
#include "app/InventoryController.h"
#include "world/WorldGenContext.h"
#include "app/WorldEffectProcessor.h"

#include "Config.h"
#include "debug/Log.h"
#include "game/EntityTransferJournal.h"
#include "game/SaveStore.h"
#include "game/SimulationCheckpoint.h"
#include "threading/ParallelRead.h"
#include "plugins/Runtime.h"

#include <algorithm>
#include <exception>
#include <limits>
#include <utility>

SessionPersistence::SessionPersistence() = default;
SessionPersistence::~SessionPersistence() = default;

void SessionPersistence::open(SaveStore selected) {
    if (attached()) throw std::logic_error("Detach the current world before opening a store");
    auto selectedStore = std::make_unique<SaveStore>(std::move(selected));
    auto selectedMetadata = selectedStore->loadMetadata();
    selectedStore->validatePluginFiles();
    if (!WorldGenContext::canLoadGeneration(selectedMetadata.generationVersion))
        throw std::runtime_error("World generation version is incompatible");
    EntityTransferJournal::recover(selectedStore->worldDirectory());
    saveStore = std::move(selectedStore);
    worldMetadata = std::move(selectedMetadata);
}

std::filesystem::path SessionPersistence::directory() const {
    return saveStore ? saveStore->worldDirectory() : std::filesystem::path{};
}

bool SessionPersistence::transferPending() const {
    return saveStore && EntityTransferJournal::exists(saveStore->worldDirectory());
}

bool SessionPersistence::canCheckpoint() const {
    return saveStore && Plugins::runtimeFault().empty() && !transferPending();
}

void SessionPersistence::detach(DimensionManager& dimensions, Player& player) {
    // A transfer journal owns recovery. A faulted plugin session must not save.
    if (pending() && !canCheckpoint()) checkpoints.discard();
    else checkpoints.reset();
    dimensions.detach(player, worldMetadata);
    saveStore.reset();
}

DimensionSimulation& SessionPersistence::prepare(DimensionManager& dimensions, DimensionId id,
                                                 const std::filesystem::path& replicaRoot) {
    return dimensions.ensure(id, worldMetadata, saveStore.get(), replicaRoot);
}

void SessionPersistence::setRule(GameRuleId id, GameRuleValue value) {
    if (id == GameRuleId::DayNightDuration)
        worldMetadata.dayNightDurationSeconds = static_cast<uint32_t>(value.number);
    else worldMetadata.gameRules.set(id, value);
}

void SessionPersistence::setTimePolicy(uint32_t id, uint32_t seconds, uint32_t advancing) {
    worldMetadata.timePolicies[id] = {seconds, advancing};
}

void SessionPersistence::setBed(DimensionId id, const glm::ivec3& bed) {
    state(id).bedSpawn = bed;
    if (id == DimensionId::Overworld) {
        state(DimensionId::Nether).anchorSpawn.reset();
        worldMetadata.bedSpawn = bed;
    }
}

void SessionPersistence::setSpawn(glm::dvec3 position) {
    worldMetadata.activeDimension = DimensionId::Overworld;
    worldMetadata.playerPosition = position;
    worldMetadata.worldSpawn = glm::ivec3(glm::floor(position));
}

void SessionPersistence::publishSpawn(glm::dvec3 position, DimensionSimulation& runtime) {
    setSpawn(position);
    worldMetadata.worldTicks = runtime.ticks;
    worldMetadata.weather = runtime.weather.saveState();
    writeMetadata();
}

void SessionPersistence::restoreSafePosition(DimensionId id) {
    auto& saved = state(id);
    if (saved.hasSafePosition) saved.playerPosition = saved.safePlayerPosition;
    if (id == DimensionId::Heaven) worldMetadata.heaven.playerPosition = saved.playerPosition;
}

void SessionPersistence::beginReplica(WorldMetadata description) {
    if (attached()) throw std::logic_error("Cannot replace a local world with replica metadata");
    worldMetadata = std::move(description);
}

void SessionPersistence::updateReplica(DimensionId id, uint32_t dayDuration, const GameRuleSet& rules, Difficulty difficulty) {
    worldMetadata.activeDimension = id;
    worldMetadata.dayNightDurationSeconds = dayDuration;
    worldMetadata.gameRules = rules;
    worldMetadata.difficulty = difficulty;
}

void SessionPersistence::restorePlayer(Player& player, InventoryController& window) const {
    player.configureRules(worldMetadata.gameMode, worldMetadata.difficulty);
    player.inventory() = worldMetadata.inventory;
    std::array<ItemStack, 9> grid;
    std::copy_n(worldMetadata.heldItems.begin() + 1, grid.size(), grid.begin());
    window.restore(worldMetadata.heldItems[0], grid, {worldMetadata.heldItems[10], worldMetadata.heldItems[11]});
    player.survivalStats().set(
        worldMetadata.health, worldMetadata.hunger,
        worldMetadata.saturation, worldMetadata.exhaustion,
        worldMetadata.foodTickTimer);
    player.experience()=worldMetadata.experience; player.enchantmentSeed=worldMetadata.enchantmentSeed;
    player.statusEffects().restore(worldMetadata.effects);
}

void SessionPersistence::recordPosition(DimensionId dimension, Player& player, DimensionSimulation& runtime) {
    auto& state = worldMetadata.dimensions[static_cast<uint32_t>(dimension)];
    state.playerPosition = player.getPosition();
    state.positioned = true;
    state.worldTicks = runtime.ticks;
    state.dayPhase = runtime.daylight.phase();
    state.weather = runtime.weather.saveState();
    if (runtime.entities.riding(0)) {
        state.playerPosition = state.hasSafePosition ? state.safePlayerPosition :
            runtime.world.generator().sampleDimensionSpawn().value_or(glm::dvec3(worldMetadata.worldSpawn) + glm::dvec3(.5,.01,.5));
    } else if (player.onGround() && player.getPosition().y >= Config::WORLD_MIN_Y) {
        state.safePlayerPosition = player.getPosition();
        state.safePosition = glm::ivec3(glm::floor(player.getPosition()));
        state.hasSafePosition = true;
    }
    if (dimension == DimensionId::Overworld) {
        worldMetadata.playerPosition = state.playerPosition;
        worldMetadata.worldTicks = runtime.ticks;
        worldMetadata.overworldDayPhase = runtime.daylight.phase();
    } else if(dimension==DimensionId::Heaven) {
        worldMetadata.heaven.playerPosition = player.getPosition();
        worldMetadata.heaven.worldTicks = runtime.ticks;
        worldMetadata.heaven.dayPhase = runtime.daylight.phase();
        if (state.hasSafePosition) {
            worldMetadata.heaven.safePosition = state.safePosition;
            worldMetadata.heaven.hasSafePosition = true;
        }
    }
    worldMetadata.activeDimension = dimension;
}

void SessionPersistence::loadPosition(DimensionId dimension, Player& player, DimensionSimulation& runtime) {
    worldMetadata.activeDimension = dimension;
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
                position = runtime.world.findSafeSpawn();
            }
            worldMetadata.heaven.playerPosition = position;
        }
        player.setPosition(position);
    }
}

void SessionPersistence::collect(const Snapshot& snapshot) {
    auto& player = snapshot.player;
    recordPosition(snapshot.dimension, player, snapshot.dimensions.at(snapshot.dimension));
    auto& host = worldMetadata.hostSimulation;
    player.captureSimulation(host);
    host.fishing = snapshot.fishing;
    host.portalInside = snapshot.portal.inside;
    host.portalCooldown = snapshot.portal.cooldown;
    host.portalRetry = snapshot.portal.retry;
    worldMetadata.inventory = player.inventory();
    worldMetadata.heldItems[0] = snapshot.window.cursor();
    const auto& grid = snapshot.window.crafting();
    std::copy(grid.begin(), grid.end(), worldMetadata.heldItems.begin() + 1);
    const auto inputs = snapshot.window.inputs();
    std::copy(inputs.begin(), inputs.end(), worldMetadata.heldItems.begin() + 10);
    worldMetadata.health = player.survivalStats().health();
    worldMetadata.hunger = player.survivalStats().hunger();
    worldMetadata.saturation = player.survivalStats().saturation();
    worldMetadata.exhaustion = player.survivalStats().exhaustion();
    worldMetadata.foodTickTimer = player.survivalStats().foodTickTimer();
    worldMetadata.effects=player.statusEffects().active();
    worldMetadata.experience=player.experience(); worldMetadata.enchantmentSeed=player.enchantmentSeed;
    for (auto [id, runtime] : snapshot.dimensions.ordered()) {
        if (!runtime.initialized) continue;
        auto& saved = state(id);
        saved.population = runtime.entities.populationState();
        saved.schedulerSequence = runtime.world.ticks.schedulerSequence();
        saved.worldTicks = runtime.ticks;
        saved.dayPhase = runtime.daylight.phase();
        saved.weather = runtime.weather.saveState();
        if (id == DimensionId::Overworld) {
            worldMetadata.worldTicks = saved.worldTicks;
            worldMetadata.overworldDayPhase = saved.dayPhase;
            worldMetadata.weather = saved.weather;
        } else if (id == DimensionId::Heaven) {
            worldMetadata.heaven.worldTicks = saved.worldTicks;
            worldMetadata.heaven.dayPhase = saved.dayPhase;
        }
    }
    worldMetadata.entities.clear();
}

void SessionPersistence::writeMetadata() {
    if (saveStore) saveStore->saveMetadata(worldMetadata);
}

static void flushDimensions(DimensionManager& dimensions, const SessionPersistence::Occupants& occupants) {
    for (auto [id, runtime] : dimensions.ordered()) {
        if (!runtime.initialized) continue;
        runtime.entities.beginChunkEntityAutosave();
        runtime.world.saves.beginModifiedChunkAutosave();
        // Loading players still occupy their world when a save drains deferred edits.
        WorldEffectProcessor::drainForSave(runtime, occupants(id));
        runtime.entities.flushChunkEntities(std::numeric_limits<size_t>::max(), true);
        runtime.world.saves.beginModifiedChunkAutosave();
        while (!runtime.world.saves.flushModifiedChunks()) {}
    }
}

void SessionPersistence::capture(const Snapshot& snapshot, const Occupants& occupants,
                                 ThreadPool& workers, GuestRegistry& guests) {
    if (!canCheckpoint()) return;
    const auto tick = snapshot.dimensions.at(snapshot.dimension).ticks;
    bool background = false;
    auto writer = captureSimulationCheckpoint(directory(), tick, [&] {
        flushDimensions(snapshot.dimensions, occupants);
        collect(snapshot);
        writeMetadata();
    }, [&](size_t count, const auto& encode) {
        // Keep tiny snapshots incremental. Larger batches can otherwise be
        // forced through a single frame by a conflicting chunk eviction.
        background = count > 8;
        ParallelRead::run(&workers, count, 2, encode);
    });
    checkpoints.start(std::move(writer), background);
    if (Plugins::runtimeFault().empty())
        for (auto [peer, guest] : guests.ordered())
            guests.save(guest, snapshot.dimensions.at(guest.profile.dimension), worldMetadata.worldSpawn);
}

void SessionPersistence::advance(const std::function<void()>& onError) {
    if (!checkpoints.pending() || !canCheckpoint()) return;
    try {
        checkpoints.advance();
    } catch (const std::exception& error) {
        LOG_ERROR("Autosave publication failed: " << error.what());
        if (onError) onError();
    }
}
