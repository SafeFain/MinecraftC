#pragma once

#include "world/World.h"

// Non-owning operations bound to a single runtime. No conversion to the simulation owner.

class WorldTicks final {
    friend class WorldRuntime;
    World& m_core;
    explicit WorldTicks(World& core) : m_core(core) {}
public:
    WorldTicks(const WorldTicks&) = delete;
    WorldTicks& operator=(const WorldTicks&) = delete;

    void setGameRules(const GameRuleSet& rules) {
        m_core.setGameRules(rules);
    }
    void tickSurvival(const glm::dvec3& playerPosition, uint64_t tick, bool raining = false) {
        m_core.tickSurvival(playerPosition, tick, raining);
    }
    void tickSurvival(const std::vector<glm::dvec3>& playerPositions, uint64_t tick, bool raining = false) {
        m_core.tickSurvival(playerPositions, tick, raining);
    }
    uint64_t schedulerSequence() const {
        return m_core.schedulerSequence();
    }
    void initializeScheduler(uint64_t tick, uint64_t sequence) {
        m_core.initializeScheduler(tick, sequence);
    }
    void restoreFluidClock(uint64_t tick) {
        m_core.restoreFluidClock(tick);
    }
    bool stepRandomTicks(const std::vector<glm::dvec3>& players, uint64_t tick, bool rain, size_t budget) {
        return m_core.stepRandomTicks(players, tick, rain, budget);
    }
    void tickWeather(const WeatherSystem& weather, bool daytime, uint64_t tick) {
        m_core.tickWeather(weather, daytime, tick);
    }
    void tickBlockEntities() {
        m_core.tickBlockEntities();
    }
    FluidTickStats tickFluids(uint64_t tick, const FluidTickBudget& budget) {
        return m_core.tickFluids(tick, budget);
    }
    size_t tickFluids(uint64_t tick, size_t maximumUpdates = Config::FLUID_UPDATES_PER_TICK) {
        return m_core.tickFluids(tick, maximumUpdates);
    }
    const LightingBatchStats& fluidLightingStatistics() const {
        return m_core.fluidLightingStatistics();
    }
    void resetFluidLightingStatistics() {
        m_core.resetFluidLightingStatistics();
    }
    void tickInteractiveBlocks(const std::function<bool(const glm::ivec3&)>& arrowPresent) {
        m_core.tickInteractiveBlocks(arrowPresent);
    }
    bool tickInteractiveBlocks(const std::function<bool(const glm::ivec3&)>& arrowPresent, RedstoneWorkBudget budget) {
        return m_core.tickInteractiveBlocks(arrowPresent, budget);
    }
};

class WorldSaves final {
    friend class WorldRuntime;
    World& m_core;
    explicit WorldSaves(World& core) : m_core(core) {}
public:
    WorldSaves(const WorldSaves&) = delete;
    WorldSaves& operator=(const WorldSaves&) = delete;

    void persistChunkAt(const glm::ivec3& position) {
        m_core.persistChunkAt(position);
    }
    bool flushModifiedChunks(size_t maxFiles = std::numeric_limits<size_t>::max()) {
        return m_core.flushModifiedChunks(maxFiles);
    }
    void beginModifiedChunkAutosave() {
        m_core.beginModifiedChunkAutosave();
    }
    bool hasPendingModifiedChunkSaves() const {
        return m_core.hasPendingModifiedChunkSaves();
    }
};

class WorldEffects final {
    friend class WorldRuntime;
    World& m_core;
    explicit WorldEffects(World& core) : m_core(core) {}
public:
    WorldEffects(const WorldEffects&) = delete;
    WorldEffects& operator=(const WorldEffects&) = delete;

    std::vector<glm::ivec3> takeTntIgnitions() {
        return m_core.takeTntIgnitions();
    }
    auto takePistonSweeps() {
        return m_core.takePistonSweeps();
    }
    std::vector<std::pair<glm::ivec3,ItemStack>> takeSupportDrops() {
        return m_core.takeSupportDrops();
    }
    std::vector<World::BlockInteractionSound> takeInteractionSounds() {
        return m_core.takeInteractionSounds();
    }
};

class WorldEdits final {
    friend class WorldRuntime;
    World& m_core;
    explicit WorldEdits(World& core) : m_core(core) {}
public:
    WorldEdits(const WorldEdits&) = delete;
    WorldEdits& operator=(const WorldEdits&) = delete;

    World::BlockEditBatch beginBlockEditBatch(BlockEditMode mode=BlockEditMode::Atomic) {
        return m_core.beginBlockEditBatch(mode);
    }
    void commitContainer(const glm::ivec3& position, BlockEntity value) {
        m_core.commitContainer(position, std::move(value));
    }
    void flushDeferredBlockEdits() {
        m_core.flushDeferredBlockEdits();
    }
};
