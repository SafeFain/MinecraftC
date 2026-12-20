#pragma once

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
#include "world/BiomeBlockLogic.h"
#include "world/ChunkMeshPipeline.h"
#include "world/ChunkStore.h"
#include "world/ChunkStreamer.h"
#include "world/FluidScheduler.h"
#include "world/WorldGenerator.h"
#include "world/WorldLighting.h"
#include "world/WorldPersistence.h"
#include "world/WorldSimulation.h"
#include "world/LodTerrainSystem.h"
#include "world/RegionGenerationData.h"
#include "world/BlockEntity.h"
#include "world/RedstoneWorldState.h"
#include "world/BlockLightLogic.h"
#include "game/GameRuleRegistry.h"
#include "game/Weather.h"

class IChunkMeshDevice;
class ThreadPool;
class SaveStore;

class World : private IChunkStreamingWorld {
public:
    DimensionId dimension() const { return m_generator.dimension(); }
    void indexNetherPortal(const glm::ivec3&);
    std::vector<glm::ivec3> savedNetherPortalsNear(const glm::dvec3&,int) const;
    void setGameRules(const GameRuleSet& rules) { m_gameRules = rules; }
    const GameRuleSet& gameRules() const { return m_gameRules; }

    World();
    ~World();

    World(const World&) = delete;
    World& operator=(const World&) = delete;

    // ── Thread pool ──────────────────────────────────────────────────
    void setThreadPool(ThreadPool* pool) {
        m_threadPool = pool;
        m_meshes.setThreadPool(pool);
        m_streamer.setThreadPool(pool);
        m_lod.setThreadPool(pool);
    }
    void setSaveStore(SaveStore* store) {
        m_saveStore = store;
        m_chunks.setSaveStore(store);
        m_persistence.setSaveStore(store);
        m_streamer.setSaveStore(store);
        m_lod.setSaveStore(store);
    }
    void persistChunkAt(const glm::ivec3& position) {
        while(redstoneTickPending())tickInteractiveBlocks([](const auto&){return false;},{});
        flushDeferredBlockEdits();
        const int cx=worldToChunkX(position.x),cz=worldToChunkZ(position.z);
        if (m_scheduler.timerChunks.count({cx,cz}))m_persistence.markTimers(cx,cz);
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
        for(const auto& entry:m_scheduler.timerChunks)
            m_persistence.markTimers(entry.first.first,entry.first.second);
        m_persistence.beginModifiedChunkAutosave();
    }
    bool hasModifiedChunks() const { return m_persistence.hasModifiedChunks(); }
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
    uint64_t schedulerSequence() const { return m_scheduler.sequence(); }
    void initializeScheduler(uint64_t tick,uint64_t sequence) {
        if(m_scheduler.size() || m_scheduler.tick() || m_scheduler.sequence())
            throw std::logic_error("Cannot reset a live scheduler");
        m_scheduler.restore({tick,sequence,false,{}});
    }
    void restoreFluidClock(uint64_t tick) {
        m_currentFluidTick=tick;
        m_fluids.restoreTick(tick);
    }
    void randomTickLava(glm::ivec3 position,uint64_t random) {m_fluids.randomTickLava(position,random);}
    uint64_t randomDraws() const {return m_simulation.randomDraws();}
    bool stepRandomTicks(const std::vector<glm::dvec3>& players,uint64_t tick,bool rain,size_t budget) {
        return m_simulation.stepRandomTicks(players,tick,rain,budget);
    }
    void tickWeather(const WeatherSystem& weather, bool daytime, uint64_t tick) {
        m_simulation.tickWeather(weather, daytime, tick);
    }
    void tickBlockEntities() { m_persistence.tickBlockEntities(); }
    void scheduleResource(const glm::ivec3& p,BlockId id,uint32_t ticks);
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
        result.insert(result.end(),m_redstone.ignitions.begin(),m_redstone.ignitions.end());
        m_redstone.ignitions.clear();return result;
    }
    // Whole structures validate and publish together. Bulk callers may step
    // through independent groups, never through the middle of a structure.
    class BlockEditBatch {
    public:
        explicit BlockEditBatch(World& owner,BlockEditMode kind):world(owner),mode(kind) {
            if(kind==BlockEditMode::Generation || kind==BlockEditMode::Restore)
                throw std::invalid_argument("Silent edits require a chunk installation");
        }
        void setBlock(glm::ivec3 p,BlockId block) { edits[Redstone::position(p)]=block; }
        bool commit();
    private:
        World& world;
        BlockEditMode mode;
        std::map<Redstone::Position,BlockId> edits;
    };
    BlockEditBatch beginBlockEditBatch(BlockEditMode mode=BlockEditMode::Atomic) {
        return BlockEditBatch(*this,mode);
    }

    BlockEntity* getBlockEntity(const glm::ivec3& position) {
        auto* result=m_persistence.getBlockEntity(position);
        if(result)notifyContainerChanged(position);
        return result;
    }
    const BlockEntity* getBlockEntity(const glm::ivec3& position) const {
        return m_persistence.getBlockEntity(position);
    }
    std::vector<glm::ivec3> loadedSpawners() const {return m_persistence.loadedSpawners();}
    std::vector<ItemStack> takeBlockEntityContents(const glm::ivec3& position) {
        return m_persistence.takeBlockEntityContents(position);
    }

    // ── Block queries ────────────────────────────────────────────────
    BlockId getBlock(int worldX, int worldY, int worldZ) const;
    // Read-only simulation query: unknown/retired chunks are not air and are never allocated.
    std::optional<BlockId> getLoadedBlock(int worldX, int worldY, int worldZ) const;
    LightSample getLight(int worldX, int worldY, int worldZ) const;
    SmoothLightSample sampleLight(const glm::dvec3& position) const;
    uint8_t getBlockLight(int worldX, int worldY, int worldZ) const;
    uint8_t getSkyLight(int worldX, int worldY, int worldZ) const;
    int getSurfaceY(int worldX, int worldZ) const;
    bool hasSkyAccess(int worldX, int worldY, int worldZ) const;
    PrecipitationType precipitationAt(int worldX, int worldY, int worldZ) const;
    Biome biomeAt(int worldX, int worldZ) const;
    CaveBiome caveBiomeAt(int worldX, int worldY, int worldZ) const;
    // 0..7 palette index of the exclusive Heaven biome at a column, for the
    // ambient particle tinting; returns 0 outside the Heaven dimension.
#ifdef MINECRAFTC_HEAVEN_TEST_QUERIES
    int heavenBiomePaletteIndex(int worldX, int worldZ) const;
#endif
    std::optional<glm::ivec2> locateBiome(Biome biome, int worldX,
                                          int worldZ) const;
    std::optional<glm::ivec3> locateStructure(
        StructureType type, int worldX, int worldZ) const;
    glm::dvec3 findSafeSpawn(int maximumRadius = 512) const;
    std::vector<WorldGenerator::VillageSpawnRequest> villageSpawnsForChunk(
        int chunkX, int chunkZ) const {
        return m_generator.villageSpawnsForChunk(chunkX, chunkZ);
    }

    // Sets a block and marks affected chunks dirty
    bool placePlayerBlock(glm::ivec3 p,BlockId id);
    uint64_t circuitDeviceSamples() const {return m_redstone.deviceSamples;}
    uint64_t circuitConsumerVisits() const {return m_redstone.consumerVisits;}
    uint64_t circuitGraphVisits() const {return m_redstone.graphVisits;}
    size_t timerPressure(int cx,int cz) const {
        const auto it=m_scheduler.timerChunks.find({cx,cz});
        return it==m_scheduler.timerChunks.end()?0:it->second.size();
    }
    auto scheduledSnapshot() const {return m_scheduler.snapshot();}
    size_t boundaryWaitCount() const {return m_dependencies.targets.size();}
    enum class QueryState { Known, Unloaded, Loading, OutsideWorld };
    QueryState queryState(int x,int y,int z) const;
    QueryState chunkState(int cx,int cz) const;
    auto& simulationTrace() { return m_scheduler.trace; }
    const auto& simulationTrace() const { return m_scheduler.trace; }
    size_t queuedUpdates() const {return m_scheduler.size()+size_t(m_ordinary.current.has_value());}
    uint64_t topologyHits() const {return m_redstone.topologyHits;}
    uint64_t topologyBuilds() const {return m_redstone.topologyBuilds;}
    const auto& updateStats() const {return m_scheduler.stats;}
    void setBlock(int worldX, int worldY, int worldZ, BlockId id);
    void touchRedstoneOre(const glm::ivec3& position);
    bool placeRedstone(const glm::ivec3& position, BlockId block);
    bool interactRedstone(const glm::ivec3& position);
    const std::vector<Redstone::PistonMotion>& pistonMotions() const {return redstoneTickPending()?m_redstone.motionView:m_redstone.motions;}
    std::vector<Redstone::PistonSweep> takePistonSweeps() {auto result=std::move(m_redstone.sweeps);m_redstone.sweeps.clear();return result;}
    bool pistonReserved(const glm::ivec3&) const;
    std::vector<BlockCollisionBox> collisionBoxesAt(const glm::ivec3&) const;
    bool redstoneTickPending() const {return m_ordinary.pending || m_redstone.phase!=RedstoneWorldState::Phase::Ready;}
    struct NaturalStats {
        uint64_t leafNodes=0,leafHits=0,boundaryWakes=0,supportChecks=0;
        uint64_t batchWrites=0,batchChanges=0,batchSkipped=0;
    };
    const NaturalStats& naturalStats() const {return m_naturalStats;}
    void queueAtomicChunkMesh(int cx,int cz) {m_redstone.atomicMeshes.emplace(cx,cz);}
    void flushDeferredBlockEdits();
    bool hasPendingRedstoneEdits() const {return !m_redstone.externalEdits.empty();}
    void notifyContainerChanged(const glm::ivec3& position) {m_redstone.containerChanged(Redstone::position(position));}
    std::vector<std::set<std::pair<int,int>>> takeBlockTransactions() {auto result=std::move(m_redstone.transactions);m_redstone.transactions.clear();return result;}
    void installReplicaMotions(uint64_t tick,std::vector<Redstone::PistonMotion> motions) {
        if(m_replicaMode && tick>=m_redstone.replicaMotionTick){m_redstone.replicaMotionTick=tick;m_redstone.motions=std::move(motions);}
    }
    uint8_t redstoneReceived(const glm::ivec3& position, bool wire, bool& known) const;
    bool placeDoor(const glm::ivec3& bottom, DoorState state);
    bool setDoorOpen(const glm::ivec3& position, bool open, bool villager = false);
    bool interactDoor(const glm::ivec3& position);
    bool placeButton(const glm::ivec3& position, ButtonState state);
    bool activateButton(const glm::ivec3& position);
    void activateButtonsAtArrow(const glm::dvec3& position);
    void tickInteractiveBlocks(const std::function<bool(const glm::ivec3&)>& arrowPresent);
    // False retains the same logical circuit tick for the next bounded call;
    // continuations do not consume button time. Both budgets must be positive.
    bool tickInteractiveBlocks(const std::function<bool(const glm::ivec3&)>& arrowPresent, RedstoneWorkBudget budget);
    bool supportsFace(const glm::ivec3& position, FaceDir outward) const;
    std::vector<std::pair<glm::ivec3,ItemStack>> takeSupportDrops() {
        auto result=std::move(m_supportDrops); m_supportDrops.clear(); return result;
    }
    std::vector<glm::ivec3> takeFallingBlocks() { auto result = std::move(m_fallingBlocks); m_fallingBlocks.clear(); return result; }
    struct BlockInteractionSound { glm::ivec3 position; bool metal, opening, button; uint8_t workstation = 255; };
    void recordWorkstationSound(glm::ivec3 position, uint8_t kind) { m_interactionSounds.push_back({position,false,false,false,kind}); }
    std::vector<BlockInteractionSound> takeInteractionSounds() {
        auto result=std::move(m_interactionSounds); m_interactionSounds.clear(); return result;
    }
    bool placeBed(const glm::ivec3& foot, BedDirection direction);
    std::optional<glm::ivec3> validBedFoot(const glm::ivec3& position) const;

    // ── Chunk management ─────────────────────────────────────────────
    Chunk* getChunk(int cx, int cz);

    // Clear all chunks and recreate the generator with a new seed/type.
    // Next update() + getChunk() calls regenerate the world from scratch.
    void resetForNewSeed(uint64_t newSeed,
                         WorldType worldType = WorldType::Normal,
                         DimensionId dimension = DimensionId::Overworld,
                         Plugins::GenerationConfig config = {});

    void setLocalRenderEnabled(bool enabled) { m_streamer.setLocalRenderEnabled(enabled); }
    // Replica clients receive authoritative near terrain and derive lighting /
    // meshes locally. They never enqueue near generation, persistence or ticks.
    void setReplicaMode(bool enabled);
    bool replicaMode() const { return m_replicaMode; }
    bool installReplicaSnapshot(int cx, int cz, const std::vector<uint16_t>& blocks);
    bool installReplicaEdits(int cx, int cz, const std::vector<std::pair<uint32_t, BlockId>>& edits);
    void setBlockMutationCallback(std::function<void(int, int, uint64_t, uint32_t, BlockId, bool)> callback) {
        m_blockMutationCallback = std::move(callback);
    }
    void setAdditionalStreamingInterests(std::vector<StreamingInterest> interests) {
        m_streamer.setAdditionalInterests(std::move(interests));
    }

    bool hasGenerationWorkers() const {return m_threadPool!=nullptr;}
    // Update chunk loading/unloading around player position
    void update(const glm::dvec3& playerPosition, int loadBudgetOverride = 0,
                const glm::dvec3& playerVelocity = glm::dvec3(0.0),
                int simulationDistance = -1) {
        if (simulationDistance>=0 && !m_limitSimulation)
            for(const auto& entry:m_scheduler.timerChunks)m_changedTimerChunks.insert(entry.first);
        m_limitSimulation=simulationDistance>=0;
        m_streamer.update(playerPosition, loadBudgetOverride, playerVelocity,simulationDistance);
    }

    // ── Async generation pipeline ──────────────────────────────────────
    // Enqueue terrain generation. Groups ungenerated chunks into N×N regions
    // for perfect cross-chunk continuity. Remaining singletons use the old path.
    void enqueueGeneration(bool loading = false) { m_streamer.enqueueGeneration(loading); }

    // Check for newly-generated chunks and apply any pending cross-region
    // tree leaves that were waiting for those chunks to finish.
    void processCompletedGenerations(
        bool rebuildLightingNow = true,
        double mainThreadBudgetMs = Config::STREAMING_MAIN_BUDGET_MS) {
        m_streamer.processCompletedGenerations(rebuildLightingNow,
                                               mainThreadBudgetMs);
    }

    // Spin-wait for initial chunk generation (called once on first startGame)
    void waitForInitialGeneration(int maxWaitMs = 150) {
        m_streamer.waitForInitialGeneration(maxWaitMs);
    }

    using GenerationProgress = StreamingProgress;
    GenerationProgress generationProgress() const {
        return m_streamer.generationProgress();
    }
    GenerationProgress loadingProgress() const {
        return m_streamer.loadingProgress();
    }
    void persistGeneratedChunks() { m_streamer.persistGeneratedChunks(); }
    std::optional<ChunkEntityLoadData>
    takePrefetchedChunkEntities(int cx, int cz) {
        return m_streamer.takePrefetchedChunkEntities(cx, cz);
    }

    // Enqueue mesh builds for dirty chunks (async via thread pool)
    void enqueueMeshBuilds(
        int maxInFlight = Config::CHUNK_MESH_TASKS_IN_FLIGHT) {
        if(!redstoneTickPending())m_meshes.enqueueMeshBuilds(maxInFlight);
    }

    // Check for completed async mesh builds and upload them to GPU.
    // maxUploads caps GL uploads per frame to avoid pipeline stalls.
    void processCompletedMeshes(IChunkMeshDevice* renderer, int maxUploads = 4,
                                size_t maxUploadBytes =
                                    Config::MESH_UPLOAD_BYTES_PER_FRAME) {
        if(!redstoneTickPending()) {
            m_meshes.processCompletedMeshes(renderer, maxUploads, maxUploadBytes);
            if(renderer && !m_redstone.atomicMeshes.empty()) {
                m_meshes.buildAtomicMeshes(renderer,m_redstone.atomicMeshes);
                m_redstone.atomicMeshes.clear();
            }
        }
    }

    // Synchronous build (for first frame or when thread pool unavailable)
    void buildMeshesSync(IChunkMeshDevice* renderer, int maxCount = 16) {
        m_meshes.buildMeshesSync(renderer, maxCount);
    }
    void invalidateGpuMeshes() {
        m_meshes.invalidateGpuMeshes();
        m_lod.releaseGpuMeshes(true);
    }
    void restoreGpuMeshes(IChunkMeshDevice* renderer = nullptr) {
        m_meshes.restoreGpuMeshes();
        m_lod.processCompleted(renderer);
    }

    std::optional<std::vector<BlockOverride>> copyKnownOverrides(int x, int z) const { return m_persistence.copyKnownOverrides(x, z); }
    std::vector<LodTileKey> selectedLodTiles() const { return m_lod.selectedTiles(); }
    void applyReplicaLod(const LodTileKey& key, uint64_t revision, const LodTileData& data) { m_lod.applyReplicaColumns(key, revision, data); }
    void clearReplicaLod() { m_lod.clearReplicaColumns(); }
    void setReplicaLodCache(const std::filesystem::path& root) { m_lod.setTransientCacheRoot(root); }
    void configureLod(const LodSettings& settings) { m_lod.configure(settings); }
    void updateLod(const glm::dvec3& playerPosition,
                   bool allowRefinements = true) {
        m_lod.update(playerPosition, Config::RENDER_DISTANCE,
                     m_chunks.activeChunks(), allowRefinements);
    }
    bool lodCoverageReady() const { return m_lod.coverageReady(); }
    float lodCoverageFraction() const { return m_lod.coverageFraction(); }
    void processCompletedLod(IChunkMeshDevice* renderer,
                             bool allowRefinements = true) {
        m_lod.processCompleted(renderer, allowRefinements);
    }
    const std::vector<LodRenderSubmission>& lodSubmissions() const {
        return m_lod.submissions();
    }
    bool lodEnabled() const { return m_lod.enabled(); }
    int lodDistanceChunks() const { return m_lod.distanceChunks(); }

    // ── Raycast ──────────────────────────────────────────────────────
    struct RaycastHit {
        glm::ivec3 blockPos;
        glm::ivec3 faceNormal;
        glm::dvec3 hitPosition{0.0};
        double distance = 0.0;
    };
    std::optional<RaycastHit> raycast(const glm::dvec3& origin,
                                      const glm::vec3& direction,
                                      float maxDistance) const;
#ifdef MINECRAFTC_HEAVEN_TEST_QUERIES
    std::optional<glm::dvec3> heavenSkywayDestination(
        const glm::ivec3& core, bool upward) const;
    bool isHeavenSkywayCore(const glm::ivec3& core) const;
    std::optional<glm::dvec3> starstepDestination(
        const glm::dvec3& origin, const glm::vec3& direction,
        float maxDistance = 96.0f) const;

#endif
    // ── Rendering ────────────────────────────────────────────────────
    const std::vector<Chunk*>& getActiveChunks() const {
        return m_chunks.activeChunks();
    }
    const std::vector<Chunk*>& getSimulationChunks() const {
        return m_chunks.simulationChunks();
    }
    bool isGeneratedAt(int worldX, int worldZ) const {
        return generatedAt(worldX, worldZ);
    }
#ifdef MINECRAFTC_HEAVEN_TEST_QUERIES
    bool isHeaven() const { return m_generator.isHeaven(); }
#endif
    uint64_t streamingRevision() const { return m_streamer.streamingRevision(); }
    bool streamingTargetReady() const { return m_streamer.streamingTargetReady(); }

    // ── Chunk coordinate helpers ─────────────────────────────────────
    static inline int worldToChunkX(double wx) {
        return static_cast<int>(std::floor(wx / Config::CHUNK_SIZE_X));
    }
    static inline int worldToChunkZ(double wz) {
        return static_cast<int>(std::floor(wz / Config::CHUNK_SIZE_Z));
    }

private:
    BlockUpdateScheduler m_scheduler;
    struct ChunkDependencyTracker {
        using Key=std::pair<int,int>;
        using Target=std::pair<Redstone::Position,Redstone::EventKind>;
        std::map<Key,std::set<Target>> waiting;
        std::map<Target,Key> targets;
        void forget(Target target) {
            const auto it=targets.find(target);
            if(it==targets.end())return;
            auto group=waiting.find(it->second);
            group->second.erase(target);
            if(group->second.empty())waiting.erase(group);
            targets.erase(it);
        }
    } m_dependencies;
    void waitForBoundary(glm::ivec3 p, Redstone::EventKind kind,BlockId id,
                         std::pair<int,int> missing,const Redstone::Event* event=nullptr);
    void activateBoundary(std::pair<int,int> key);
    void touchTimerChunk(std::pair<int,int> key);
    bool m_limitSimulation=false;
    std::set<std::pair<int,int>> m_changedTimerChunks;
    RedstoneWorldState m_redstone;
    std::map<std::pair<int,int>,std::vector<Redstone::Event>> m_pausedUpdates;

    void scheduleOrdinary(glm::ivec3 p,Redstone::EventKind kind,BlockId id,uint32_t delay);
    bool tickOrdinary(const std::function<bool(const glm::ivec3&)>& arrowPresent);
    struct OrdinaryWork {
        bool pending=false;
        size_t remaining=0,gravity=0;
        std::optional<Redstone::Event> current;
    } m_ordinary;
    NaturalStats m_naturalStats;
    using LeafSection=std::tuple<int,int,int>;
    void invalidateLeafColumn(int cx,int cz);
    std::map<LeafSection,std::map<Redstone::Position,uint8_t>> m_leafPaths;
    static LeafSection leafSection(Redstone::Position p);
    void invalidateCanopy(glm::ivec3 p);
    void snapshotTimers(int cx,int cz,std::vector<PersistedBlockEntity>& entities,std::vector<SavedBlockTick>& ticks);
    void drainNeighbors();
    friend struct BlockBehaviorRegistry;
    std::deque<NeighborChange> m_neighbors;
    std::set<Redstone::Position> m_notified;
    bool m_draining=false;
    size_t m_neighborBudget=Config::NEIGHBOR_BUDGET;
    void checkSupport(const glm::ivec3& q, bool resolveLegacyTorch = false);
    void retireRedstoneChunkUnlocked(int,int,bool);
    void registerRedstone(const glm::ivec3&,BlockId,bool notifyObservers,const std::vector<uint8_t>* saved=nullptr);
    void redstoneChanged(const glm::ivec3&,BlockId previous,BlockId current);
    bool tickRedstone(RedstoneWorkBudget budget);
    bool tickPistons(size_t& work);
    bool startPiston(Redstone::Position,bool);
    void applyBlockTransaction(const std::map<Redstone::Position,BlockId>&,BlockEditMode);
    void finishBlockChange(const glm::ivec3&,BlockId,BlockId,bool,uint64_t revision=0);
    bool chunkPinned(int,int) const override;
    bool m_blockTransaction=false,m_pistonCommit=false,m_runningInteractive=false;
    struct PendingBlockChange {glm::ivec3 position;BlockId previous,current;bool record;uint64_t revision;};
    std::vector<PendingBlockChange> m_pendingBlockChanges;
    uint8_t redstoneOutput(const glm::ivec3&,Redstone::Face,bool wire,bool& known) const;
    uint8_t redstoneConducted(const glm::ivec3&,bool strongOnly,bool& known) const;
    void publishRedstone(Redstone::Position, const Redstone::State&);
    void notifyRedstoneObservers(Redstone::Position);
    bool m_replicaMode = false;
    std::function<void(int, int, uint64_t, uint32_t, BlockId, bool)> m_blockMutationCallback;
    GameRuleSet m_gameRules;
    friend class ChunkMeshPipeline;
    friend class FluidScheduler;
    friend class WorldSimulation;
    bool m_portalValidationActive=false;
    bool m_pairMutation = false;
    std::set<std::tuple<int,int,int>> m_pendingDoorPower;
    std::vector<std::pair<glm::ivec3,ItemStack>> m_supportDrops;
    std::vector<glm::ivec3> m_fallingBlocks;
    std::vector<BlockInteractionSound> m_interactionSounds;
    void refreshDoorPower(const glm::ivec3& position);
    void updateButtonPower(const glm::ivec3& position, const ButtonState& state);
    void validateInteractiveNeighbors(const glm::ivec3& position,BlockId previous,BlockId current);
    ChunkStore m_chunks;
    WorldPersistence m_persistence{m_chunks};
    FluidScheduler m_fluids{*this};
    ChunkMeshPipeline m_meshes{*this, m_chunks};
    WorldGenerator m_generator;
    ChunkStreamer m_streamer{*this, m_chunks, m_generator};
    LodTerrainSystem m_lod;
    WorldLighting m_lighting{m_chunks};
    WorldSimulation m_simulation{*this, m_persistence, m_chunks};

    // ChunkMeshPipeline reads the streaming cursor state for near-to-far
    // mesh prioritization.
    int centerChunkX() const { return m_streamer.centerChunkX(); }
    int centerChunkZ() const { return m_streamer.centerChunkZ(); }
    int meshChunksPerFrame() const { return m_streamer.meshChunksPerFrame(); }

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

    ThreadPool* m_threadPool = nullptr;
    SaveStore* m_saveStore = nullptr;

    struct FluidMutation {
        glm::ivec3 position{0};
        BlockId previous = BlockId::AIR;
        BlockId current = BlockId::AIR;
    };
    struct FluidPositionHash {
        size_t operator()(const glm::ivec3& p) const {
            size_t h = std::hash<int>{}(p.x);
            h ^= std::hash<int>{}(p.y) + 0x9e3779b9u + (h << 6) + (h >> 2);
            h ^= std::hash<int>{}(p.z) + 0x9e3779b9u + (h << 6) + (h >> 2);
            return h;
        }
    };
    void beginFluidBatch(uint64_t tick);
    const std::vector<FluidMutation>& endFluidBatch();
    uint64_t currentFluidTick() const { return m_currentFluidTick; }
    bool m_fluidBatchActive = false;
    uint64_t m_currentFluidTick = 0;
    std::vector<FluidMutation> m_fluidMutations;
    std::vector<FluidMutation> m_uniqueFluidMutations;
    std::vector<glm::ivec3> m_fluidLightingPositions;
    std::unordered_map<glm::ivec3, size_t, FluidPositionHash>
        m_fluidMutationIndices;

    bool generatedAt(int worldX, int worldZ) const;
    void setBlockInternal(int worldX, int worldY, int worldZ, BlockId id,
                          bool recordOverride);
    void setDerivedBlock(const glm::ivec3& position, BlockId id);
};
