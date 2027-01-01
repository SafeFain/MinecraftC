#pragma once

#include <span>

#include <unordered_map>
#include <memory>
#include <vector>
#include <shared_mutex>
#include <optional>
#include <functional>
#include <unordered_set>
#include <atomic>
#include <queue>
#include <set>
#include <tuple>
#include <limits>

#include <glm/glm.hpp>

#include "Config.h"
#include "world/Chunk.h"
#include "world/WorldObservation.h"
#include "world/BiomeBlockLogic.h"
#include "world/ChunkStore.h"
#include "world/FluidScheduler.h"
#include "world/WorldGenerator.h"
#include "world/WorldLighting.h"
#include "world/WorldPersistence.h"
#include "world/WorldSimulation.h"
#include "world/RegionGenerationData.h"
#include "world/BlockEntity.h"
#include "world/RedstoneSystem.h"
#include "world/BlockMutationService.h"
#include "world/BlockLightLogic.h"
#include "game/GameRuleRegistry.h"
#include "game/Weather.h"

class IBlockStorage;

// Authoritative block state and ordered simulation. Rendering and streaming
// are separate owners. Neither can inspect transaction internals.
class World final : private IBlockMutationHost, private ISimulationWorld, private IChunkStreamingWorld, private IFluidWorld,
               public IPlayerWorld, public IEntityWorld,
              public IWorldScene, public IWorldDiagnostics, public IEnvironmentView {
public:
    explicit World(ContentContext content = {}, uint64_t seed = Config::WORLD_SEED,
                   WorldType type = WorldType::Normal, DimensionId id = DimensionId::Overworld,
                   Plugins::GenerationConfig generation = {});
    World(const World&) = delete;
    World& operator=(const World&) = delete;
    uint64_t streamingRevision() const override { return 0; }
    void generateChunk(int cx, int cz);
    bool unloadChunk(int cx, int cz);

    const Plugins::ContentState& registry() const override { return m_content.state(); }
    DimensionId dimension() const override { return m_generator.dimension(); }
    void indexNetherPortal(const glm::ivec3&);
    std::vector<glm::ivec3> savedNetherPortalsNear(const glm::dvec3&,int) const;
    void setGameRules(const GameRuleSet& rules) { m_gameRules = rules; }
    const GameRuleSet& gameRules() const override { return m_gameRules; }

    bool ignitePortal(const glm::ivec3&) override;
    bool applyExplosion(const std::vector<glm::ivec3>&) override;
    const Chunk* findResidentChunk(int x, int z) const override { return m_chunks.find(x, z); }
    uint64_t terrainSeed() const override { return m_generator.getSeed(); }
    const Plugins::GenerationConfig& terrainConfig() const override { return m_generator.generationConfig(); }
    std::vector<MC_GenerationLayer> terrainLayers(int x, int z) const override {
        return m_generator.sampleGenerationLayers(x, z);
    }
    const NetherGenerator& netherTerrain() const override { return m_generator.nether(); }
    NetherBiome netherBiome(int x, int z) const override { return netherTerrain().biomeAt(x, z); }

    void persistChunkAt(const glm::ivec3& position) {
        while(redstoneTickPending())tickInteractiveBlocks([](const auto&){return false;},{});
        flushDeferredBlockEdits();
        const int cx=worldToChunkX(position.x),cz=worldToChunkZ(position.z);
        if (m_timeline.events().timerChunks.count({cx,cz}))m_persistence.markTimers(cx,cz);
        m_chunks.withUnique([&](ChunkStore&){m_persistence.saveOverrides(cx,cz);m_persistence.saveBlockEntities(cx,cz);});
    }
    bool flushModifiedChunks(size_t maxFiles = std::numeric_limits<size_t>::max()) {
        const bool draining=redstoneTickPending() || hasPendingRedstoneEdits();
        if(redstoneTickPending()) {
            tickInteractiveBlocks([](const auto&){return false;},{});
            if(redstoneTickPending())return false;
        }
        flushDeferredBlockEdits();
        if(draining)beginModifiedChunkAutosave();
        return m_persistence.flushModifiedChunks(maxFiles);
    }
    void beginModifiedChunkAutosave() {
        for(const auto& entry:m_timeline.events().timerChunks)
            m_persistence.markTimers(entry.first.first,entry.first.second);
        m_persistence.beginModifiedChunkAutosave();
    }
    bool hasModifiedChunks() const override { return m_persistence.hasModifiedChunks(); }
    bool hasPendingModifiedChunkSaves() const {
        return m_persistence.hasPendingModifiedChunkSaves();
    }
    void tickSurvival(const glm::dvec3& playerPosition, uint64_t tick,
                      bool raining = false) {
        m_simulation.tickSurvival(playerPosition, tick, raining);
    }
    void tickSurvival(const std::vector<glm::dvec3>& playerPositions, uint64_t tick,
                      bool raining = false) {
        m_simulation.tickSurvival(playerPositions, tick, raining);
    }
    uint64_t schedulerSequence() const { return m_timeline.events().sequence(); }
    void initializeScheduler(uint64_t tick,uint64_t sequence) {
        if(m_timeline.events().size() || m_timeline.events().tick() || m_timeline.events().sequence())
            throw std::logic_error("Cannot reset a live scheduler");
        m_timeline.events().restore({tick,sequence,false,{}});
    }
    void restoreFluidClock(uint64_t tick) {
        m_currentFluidTick=tick;
        m_fluids.restoreTick(tick);
    }
    WorldSimulation& simulation() { return m_simulation; }
    void randomTickLava(glm::ivec3 position,uint64_t random) override {m_fluids.randomTickLava(position,random);}
    uint64_t randomDraws() const override {return m_simulation.randomDraws();}
    bool stepRandomTicks(const std::vector<glm::dvec3>& players,uint64_t tick,bool rain,size_t budget) {
        return m_simulation.stepRandomTicks(players,tick,rain,budget);
    }
    void tickWeather(const WeatherSystem& weather, bool daytime, uint64_t tick) {
        m_simulation.tickWeather(weather, daytime, tick);
    }
    void tickBlockEntities() { m_persistence.tickBlockEntities(); }
    void scheduleResource(const glm::ivec3& p,BlockId id,uint32_t ticks) override;
    const WorldGenerator& generator() const {return m_generator;}
    FluidTickStats tickFluids(uint64_t tick,
                              const FluidTickBudget& budget) {
        m_currentFluidTick = tick;
        return m_fluids.tick(tick, budget);
    }
    const LightingBatchStats& fluidLightingStatistics() const {
        return m_lighting.statistics();
    }
    void resetFluidLightingStatistics() { m_lighting.resetStatistics(); }
    size_t tickFluids(
        uint64_t tick,
        size_t maximumUpdates = Config::FLUID_UPDATES_PER_TICK) {
        return tickFluids(tick, FluidTickBudget{maximumUpdates}).updated;
    }
    std::vector<glm::ivec3> takeTntIgnitions() {
        auto result=m_simulation.takeTntIgnitions();
        m_circuits.appendIgnitions(result);
        return result;
    }
    // Whole structures validate and publish together. Bulk callers may step
    // through independent groups, never through the middle of a structure.
    using BlockEditBatch = BlockMutationService::BlockEditBatch;
    BlockEditBatch beginBlockEditBatch(BlockEditMode mode=BlockEditMode::Atomic) {
        return BlockEditBatch(m_edit,mode);
    }

    void clearFurnaceExperience(const glm::ivec3& position) override {
        const auto* furnace = std::as_const(*this).getBlockEntity(position);
        if (furnace && furnace->type == BlockEntityType::Furnace && !furnace->furnaceExperience.empty())
            m_persistence.getBlockEntity(position)->furnaceExperience.clear();
    }
    void setSpawnerDelay(const glm::ivec3& position, uint32_t delay) override {
        const auto block = getLoadedBlock(position.x,position.y,position.z);
        if (block != BlockId::BLAZE_SPAWNER && block != BlockId::MAGMA_SPAWNER) return;
        if (auto* state = m_persistence.getBlockEntity(position))
            state->burnRemaining = static_cast<decltype(state->burnRemaining)>(delay);
    }
    BlockEntity* getBlockEntity(const glm::ivec3& position) {
        auto* result=m_persistence.getBlockEntity(position);
        if(result)notifyContainerChanged(position);
        return result;
    }
    // Owner-thread transaction, following successful window revision checks.
    void commitContainer(const glm::ivec3& position, BlockEntity value) {
        auto* destination = m_persistence.getBlockEntity(position);
        if (!destination || destination->type != value.type)
            throw std::logic_error("Container disappeared during transaction");
        *destination = std::move(value);
        notifyContainerChanged(position);
    }
    const BlockEntity* getBlockEntity(const glm::ivec3& position) const override {
        return m_persistence.getBlockEntity(position);
    }
    std::vector<glm::ivec3> loadedSpawners() const override {return m_persistence.loadedSpawners();}
    std::vector<ItemStack> takeBlockEntityContents(const glm::ivec3& position) override {
        return m_persistence.takeBlockEntityContents(position);
    }

    // ── Block queries ────────────────────────────────────────────────
    BlockId getBlock(int worldX, int worldY, int worldZ) const override;
    // Read-only simulation query: unknown/retired chunks are not air and are never allocated.
    std::optional<BlockId> getLoadedBlock(int worldX, int worldY, int worldZ) const override;
    LightSample getLight(int worldX, int worldY, int worldZ) const;
    SmoothLightSample sampleLight(const glm::dvec3& position) const override;
    uint8_t getBlockLight(int worldX, int worldY, int worldZ) const override;
    uint8_t getSkyLight(int worldX, int worldY, int worldZ) const override;
    int getSurfaceY(int worldX, int worldZ) const override;
    bool hasSkyAccess(int worldX, int worldY, int worldZ) const override;
    PrecipitationType precipitationAt(int worldX, int worldY, int worldZ) const override;
    Biome biomeAt(int worldX, int worldZ) const override;
    CaveBiome caveBiomeAt(int worldX, int worldY, int worldZ) const override;
    // 0..7 palette index of the exclusive Heaven biome at a column, for the
    // ambient particle tinting; returns 0 outside the Heaven dimension.
#ifdef MINECRAFTC_HEAVEN_TEST_QUERIES
    int heavenBiomePaletteIndex(int worldX, int worldZ) const;
#endif
    std::optional<glm::ivec2> locateBiome(Biome biome, int worldX,
                                          int worldZ) const;
    std::optional<glm::ivec3> locateStructure(
        StructureType type, int worldX, int worldZ) const;
    glm::dvec3 findSafeSpawn(int maximumRadius = 512) const override;
    std::vector<WorldGenerator::VillageSpawnRequest> villageSpawnsForChunk(
        int chunkX, int chunkZ) const override {
        return m_generator.villageSpawnsForChunk(chunkX, chunkZ);
    }

    // Sets a block and marks affected chunks dirty
    bool placePlayerBlock(glm::ivec3 p,BlockId id) override;
    uint64_t circuitDeviceSamples() const {return m_circuits.diagnostics().deviceSamples;}
    uint64_t circuitConsumerVisits() const {return m_circuits.diagnostics().consumerVisits;}
    uint64_t circuitGraphVisits() const override {return m_circuits.diagnostics().graphVisits;}
    size_t timerPressure(int cx,int cz) const override {
        const auto it=m_timeline.events().timerChunks.find({cx,cz});
        return it==m_timeline.events().timerChunks.end()?0:it->second.size();
    }
    auto scheduledSnapshot() const {return m_timeline.events().snapshot();}
    size_t boundaryWaitCount() const override {return m_timeline.boundaryWaitCount();}
    enum class QueryState { Known, Unloaded, Loading, OutsideWorld };
    QueryState queryState(int x,int y,int z) const;
    QueryState chunkState(int cx,int cz) const;
    auto& simulationTrace() { return m_timeline.events().trace; }
    const BlockUpdateScheduler::Trace& simulationTrace() const override { return m_timeline.events().trace; }
    size_t queuedUpdates() const override {return m_timeline.events().size()+size_t(m_updates.hasCurrent());}
    uint64_t topologyHits() const override {return m_circuits.diagnostics().topologyHits;}
    uint64_t topologyBuilds() const override {return m_circuits.diagnostics().topologyBuilds;}
    const BlockUpdateScheduler::Stats& updateStats() const override {return m_timeline.events().stats;}
    void setBlock(int worldX, int worldY, int worldZ, BlockId id) override;
    void touchRedstoneOre(const glm::ivec3& position) override;
    bool placeRedstone(const glm::ivec3& position, BlockId block) override;
    bool interactRedstone(const glm::ivec3& position) override;
    const std::vector<Redstone::PistonMotion>& pistonMotions() const override {
        return m_pistons.visible(redstoneTickPending());
    }
    auto takePistonSweeps() { return m_pistons.takeSweeps(); }
    bool pistonReserved(const glm::ivec3& p) const override { return m_pistons.pistonReserved(p); }
    std::vector<BlockCollisionBox> collisionBoxesAt(const glm::ivec3& p) const override {
        return m_pistons.collisionBoxesAt(p,redstoneTickPending());
    }
    bool redstoneTickPending() const override { return m_updates.pending() || m_circuits.pending(); }
    const NaturalStats& naturalStats() const override {return m_naturalStats;}
    using ChunkGroup = std::set<std::pair<int, int>>;
    using TransactionSink = std::function<void(ChunkGroup)>;
    void setTransactionSink(TransactionSink sink) { m_edit.setSink(std::move(sink)); }
    void flushDeferredBlockEdits();
    bool hasPendingRedstoneEdits() const {return !m_circuits.diagnostics().externalEdits.empty();}
    void notifyContainerChanged(const glm::ivec3& position) {m_circuits.containerChanged(Redstone::position(position));}
    uint8_t redstoneReceived(const glm::ivec3& position, bool wire, bool& known) const {
        return m_circuits.redstoneReceived(position,wire,known);
    }
    bool placeDoor(const glm::ivec3& bottom, DoorState state) override;
    bool setDoorOpen(const glm::ivec3& position, bool open, bool villager = false) override;
    bool interactDoor(const glm::ivec3& position) override;
    bool placeButton(const glm::ivec3& position, ButtonState state) override;
    bool activateButton(const glm::ivec3& position) override;
    void activateButtonsAtArrow(const glm::dvec3& position) override;
    void tickInteractiveBlocks(const std::function<bool(const glm::ivec3&)>& arrowPresent);
    // False retains the same logical circuit tick for the next bounded call;
    // continuations do not consume button time. Both budgets must be positive.
    bool tickInteractiveBlocks(const std::function<bool(const glm::ivec3&)>& arrowPresent, RedstoneWorkBudget budget);
    bool supportsFace(const glm::ivec3& position, FaceDir outward) const;
    std::vector<std::pair<glm::ivec3,ItemStack>> takeSupportDrops() {
        auto result=std::move(m_supportDrops); m_supportDrops.clear(); return result;
    }
    std::vector<glm::ivec3> takeFallingBlocks() override { auto result = std::move(m_fallingBlocks); m_fallingBlocks.clear(); return result; }
    struct BlockInteractionSound { glm::ivec3 position; bool metal, opening, button; uint8_t workstation = 255; };
    void recordWorkstationSound(glm::ivec3 position, uint8_t kind) override { m_interactionSounds.push_back({position,false,false,false,kind}); }
    std::vector<BlockInteractionSound> takeInteractionSounds() {
        auto result=std::move(m_interactionSounds); m_interactionSounds.clear(); return result;
    }
    bool placeBed(const glm::ivec3& foot, BedDirection direction) override;
    std::optional<glm::ivec3> validBedFoot(const glm::ivec3& position) const override;

    // ── Chunk management ─────────────────────────────────────────────
    Chunk* getChunk(int cx, int cz);

    // Replica clients receive authoritative near terrain and derive lighting /
    // meshes locally. They never enqueue near generation, persistence or ticks.

    bool replicaMode() const override { return m_replicaMode; }
    void setBlockMutationCallback(std::function<void(int, int, uint64_t, uint32_t, BlockId, bool)> callback) {
        m_blockMutationCallback = std::move(callback);
    }
    std::optional<std::vector<BlockOverride>> copyKnownOverrides(int x, int z) const { return m_persistence.copyKnownOverrides(x, z); }
    // ── Raycast ──────────────────────────────────────────────────────
    std::optional<RaycastHit> raycast(const glm::dvec3& origin,
                                      const glm::vec3& direction,
                                      float maxDistance) const override;
#ifdef MINECRAFTC_HEAVEN_TEST_QUERIES
    std::optional<glm::dvec3> heavenSkywayDestination(
        const glm::ivec3& core, bool upward) const;
    bool isHeavenSkywayCore(const glm::ivec3& core) const;
    std::optional<glm::dvec3> starstepDestination(
        const glm::dvec3& origin, const glm::vec3& direction,
        float maxDistance = 96.0f) const;

#endif
    // ── Rendering ────────────────────────────────────────────────────
    std::span<const Chunk* const> getActiveChunks() const override {
        return m_chunks.activeChunks();
    }
    std::span<const Chunk* const> getSimulationChunks() const override {
        return m_chunks.simulationChunks();
    }
    bool isGeneratedAt(int worldX, int worldZ) const override {
        return generatedAt(worldX, worldZ);
    }
#ifdef MINECRAFTC_HEAVEN_TEST_QUERIES
    bool isHeaven() const override { return m_generator.isHeaven(); }
#endif
    // ── Chunk coordinate helpers ─────────────────────────────────────
    static int worldToChunkX(double x) { return ChunkCoordinates::worldToChunkX(x); }
    static int worldToChunkZ(double z) { return ChunkCoordinates::worldToChunkZ(z); }

private:
    BlockTimeline m_timeline;
    void waitForBoundary(glm::ivec3 p, Redstone::EventKind kind,BlockId id,
                         std::pair<int,int> missing,const Redstone::Event* event=nullptr) override;
    void touchTimerChunk(std::pair<int,int> key) override;

    void scheduleOrdinary(glm::ivec3 p,Redstone::EventKind kind,BlockId id,uint32_t delay);
    bool tickOrdinary(const std::function<bool(const glm::ivec3&)>& arrowPresent);
    NaturalStats m_naturalStats;
    BlockUpdateSystem m_updates;
    void snapshotTimers(int cx,int cz,std::vector<PersistedBlockEntity>& entities,std::vector<SavedBlockTick>& ticks);
    void drainNeighbors() override;
    void onRemoved(glm::ivec3, BlockId);
    void onPlaced(glm::ivec3, BlockId);
    std::vector<glm::ivec3> activeFires(uint64_t round, size_t limit) const override {
        return m_persistence.activeFires(round, limit);
    }
    bool scheduleLeaf(glm::ivec3 position, BlockId block) override {
        if (m_persistence.persistentLeaf(position)) return false;
        scheduleOrdinary(position, Redstone::EventKind::Leaf, block, 1);
        return true;
    }
    bool commitGrowth(const std::vector<BlockEdit>& edits) override {
        auto batch = beginBlockEditBatch();
        for (const auto& edit : edits) batch.setBlock(edit.position, edit.block);
        return batch.commit();
    }
    void checkSupport(const glm::ivec3& q, bool resolveLegacyTorch = false);
    void finishBlockChange(const glm::ivec3&,BlockId,BlockId,bool,uint64_t revision=0) override;
    bool chunkPinned(int x,int z) const override {
        return m_circuits.pending() || m_pistons.chunkPinned(x,z,m_replicaMode);
    }
    bool m_runningInteractive = false;
    bool acceptsEdit() const override {
        return (!redstoneTickPending() || m_runningInteractive) && !m_replicaMode;
    }
    bool circuitPublishing() const override { return m_circuits.diagnostics().publishing; }
    bool m_replicaMode = false;
    std::function<void(int, int, uint64_t, uint32_t, BlockId, bool)> m_blockMutationCallback;
    GameRuleSet m_gameRules;
    BlockUpdateScheduler& fluidTimers() override { return m_timeline.events(); }
    bool fluidBatchActive() const override { return m_fluidBatchActive; }
    bool limitedSimulation() const override { return m_timeline.isLimited(); }
    void markFluidTimers(int x, int z) override { m_persistence.markTimers(x, z); }
    bool m_portalValidationActive=false;
    std::vector<std::pair<glm::ivec3,ItemStack>> m_supportDrops;
    std::vector<glm::ivec3> m_fallingBlocks;
    std::vector<BlockInteractionSound> m_interactionSounds;
    void refreshDoorPower(const glm::ivec3& position);
    void updateButtonPower(const glm::ivec3& position, const ButtonState& state);
    void validateInteractiveNeighbors(const glm::ivec3& position,BlockId previous,BlockId current);
private:
    friend class WorldRuntime;
    uint64_t fluidTick() const { return m_currentFluidTick; }
    void resetBlocks(uint64_t seed, WorldType type, DimensionId dimension, Plugins::GenerationConfig config);
    void changeReplicaMode(bool enabled);
    WorldLighting& lightingForReplica() { return m_lighting; }
    void installMotions(std::vector<Redstone::PistonMotion> motions) {
        m_pistons.installReplica(std::move(motions));
    }
    const bool& replicaEnabled() const { return m_replicaMode; }
    std::function<void(Chunk&)> m_releaseMesh;
    std::function<void(int,int)> m_invalidateMesh;
    void releaseRetiringMesh(Chunk& chunk) { if (m_releaseMesh) m_releaseMesh(chunk); }
    void invalidateTogether(int x, int z) override {
        if (m_invalidateMesh) m_invalidateMesh(x,z);
    }
    void prepareStreaming(int simulationDistance) {
        m_timeline.setLimited(simulationDistance >= 0);
    }
    void bindExecutor(SimulationExecutor executor) {
        m_executor = std::move(executor);
        m_simulation.setExecutor(m_executor);
    }
    void onCycle(std::function<void(uint64_t,glm::ivec3)> f) { m_circuits.onCycle(std::move(f)); }
    void bindStorage(IBlockStorage* store) {
        m_saveStore = store;
        m_pistons.bind(store);
        m_persistence.setSaveStore(store);
    }
    ContentContext m_content;
    ChunkStore m_chunks;
    WorldGenerator m_generator;

private:
    WorldPersistence m_persistence{m_chunks};
    FluidScheduler m_fluids{*this};
    WorldLighting m_lighting{m_chunks};
    WorldSimulation m_simulation{*this};
    BlockMutationService m_edit{*this, m_updates, m_lighting, m_chunks, m_naturalStats};

    // ChunkStreamer can request these operations only through its streaming
    // interface; it cannot access persistence, mesh or lighting owners directly.
    void retireChunkUnlocked(Chunk& chunk, bool keepWarm) override;
    void installLoadedChunkDataUnlocked(
        int cx, int cz, const std::vector<BlockOverride>& overrides,
        const std::vector<PersistedBlockEntity>& entities,const std::vector<SavedBlockTick>& ticks) override;
    void forEachOverrideInChunkUnlocked(
        int cx, int cz,
        const std::function<void(uint32_t, BlockId)>& visitor) const override;
    bool overridesAppliedUnlocked(int cx, int cz) const override;
    void applySavedChunkDataUnlocked(int cx, int cz) override;
    void registerGeneratedBlockEntityUnlocked(
        int cx, int cz, uint32_t localIndex, BlockId id,
        StructureLootProfile lootProfile, uint64_t lootSeed,
        const RegionGenerationData::PendingBlock* metadata = nullptr) override;
    void scheduleLoadedTorchesUnlocked(const Chunk& chunk) override;
    void markStreamingLightDirty() override;
    void scheduleStreamingFluid(const glm::ivec3& position) override;
    void rebuildStreamingLightingIfDirty() override;

    SimulationExecutor m_executor;
    IBlockStorage* m_saveStore = nullptr;
    PistonSystem m_pistons{*this,m_persistence,m_chunks,m_edit,m_fluids,
        [this](glm::ivec3 p, ItemStack item){ m_supportDrops.emplace_back(p,item); },
        [this](glm::ivec3 p, bool extending) {
            m_interactionSounds.push_back({p,false,extending,false,static_cast<uint8_t>(extending?5:6)});
        }};
    RedstoneSystem m_circuits{*this,m_timeline,m_persistence,m_edit,m_pistons,m_executor,
        [this](const glm::ivec3& p){ refreshDoorPower(p); },
        [this](int x,int z){ return generatedAt(x,z); }};

    struct FluidPositionHash {
        size_t operator()(const glm::ivec3& p) const {
            size_t h = std::hash<int>{}(p.x);
            h ^= std::hash<int>{}(p.y) + 0x9e3779b9u + (h << 6) + (h >> 2);
            h ^= std::hash<int>{}(p.z) + 0x9e3779b9u + (h << 6) + (h >> 2);
            return h;
        }
    };
    void beginFluidBatch(uint64_t tick) override;
    const std::vector<FluidMutation>& endFluidBatch() override;
    uint64_t currentFluidTick() const { return m_currentFluidTick; }
    bool m_fluidBatchActive = false;
    uint64_t m_currentFluidTick = 0;
    std::vector<FluidMutation> m_fluidMutations;
    std::vector<FluidMutation> m_uniqueFluidMutations;
    std::vector<glm::ivec3> m_fluidLightingPositions;
    std::unordered_map<glm::ivec3, size_t, FluidPositionHash>
        m_fluidMutationIndices;

    bool generatedAt(int worldX, int worldZ) const override;
    void setBlockInternal(int worldX, int worldY, int worldZ, BlockId id,
                          bool recordOverride);
    void setDerivedBlock(const glm::ivec3& position, BlockId id) override;
};
