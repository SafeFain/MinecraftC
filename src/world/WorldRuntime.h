#pragma once

#include "world/WorldOperations.h"
#include "world/RuntimeViews.h"
#include "world/WorldStorage.h"
#include "world/WorldStreaming.h"
#include "world/WorldReplication.h"
#include "world/WorldPresentation.h"

// Members stop before their borrowed simulation state is destroyed.
class WorldRuntime final : public IPlayerWorld, public IEntityWorld,
        public IEnvironmentView, public IWorldScene, public IWorldDiagnostics,
        public ILandingView, public IOverrideSource, public ITransactionSource {
    friend struct WorldRuntimeFixture;
    World m_core;

    class MeshSource final : public IMeshSource {
        WorldRuntime& owner;
    public:
        explicit MeshSource(WorldRuntime& runtime) : owner(runtime) {}
        bool redstoneTickPending() const override { return owner.redstoneTickPending(); }
        BlockId getBlock(int x, int y, int z) const override { return owner.getBlock(x, y, z); }
        LightSample getLight(int x, int y, int z) const override { return owner.getLight(x, y, z); }
        const WorldGenerator& generator() const override { return owner.generator(); }
        int renderDistance() const override { return owner.streaming.renderDistance(); }
        int centerChunkX() const override { return owner.streaming.m_streamer.centerChunkX(); }
        int centerChunkZ() const override { return owner.streaming.m_streamer.centerChunkZ(); }
        int meshChunksPerFrame() const override { return owner.streaming.m_streamer.meshChunksPerFrame(); }
        uint64_t currentFluidTick() const override { return owner.m_core.fluidTick(); }
    } m_source{*this};

public:
    using BlockEditBatch = World::BlockEditBatch;
    using TransactionSink = World::TransactionSink;
    using QueryState = World::QueryState;
    using BlockInteractionSound = World::BlockInteractionSound;

    WorldTicks ticks{m_core};
    WorldSaves saves{m_core};
    WorldEffects effects{m_core};
    WorldEdits edits{m_core};
    WorldStreaming streaming;
    WorldPresentation presentation;
    WorldReplication replication;

    explicit WorldRuntime(ContentContext content = {});
    ~WorldRuntime() override;

    WorldRuntime(const WorldRuntime&) = delete;
    WorldRuntime& operator=(const WorldRuntime&) = delete;

    const Plugins::ContentState& registry() const override { return m_core.registry(); }
    DimensionId dimension() const override { return m_core.dimension(); }
    std::vector<glm::ivec3> savedNetherPortalsNear(const glm::dvec3& position, int radius) const { return m_core.savedNetherPortalsNear(position, radius); }
    const GameRuleSet& gameRules() const override { return m_core.gameRules(); }
    bool ignitePortal(const glm::ivec3& position) override { return m_core.ignitePortal(position); }
    bool applyExplosion(const std::vector<glm::ivec3>& positions) override { return m_core.applyExplosion(positions); }
    const Chunk* findResidentChunk(int x, int z) const override { return m_core.findResidentChunk(x, z); }
    uint64_t terrainSeed() const override { return m_core.terrainSeed(); }
    const Plugins::GenerationConfig& terrainConfig() const override { return m_core.terrainConfig(); }
    std::vector<MC_GenerationLayer> terrainLayers(int x, int z) const override { return m_core.terrainLayers(x, z); }
    const NetherGenerator& netherTerrain() const override { return m_core.netherTerrain(); }
    NetherBiome netherBiome(int x, int z) const override { return m_core.netherBiome(x, z); }
    bool hasModifiedChunks() const override { return m_core.hasModifiedChunks(); }
    uint64_t randomDraws() const override { return m_core.randomDraws(); }
    void scheduleResource(const glm::ivec3& p, BlockId id, uint32_t delay) override { m_core.scheduleResource(p, id, delay); }
    const WorldGenerator& generator() const override { return m_core.generator(); }
    void clearFurnaceExperience(const glm::ivec3& position) override { m_core.clearFurnaceExperience(position); }
    void setSpawnerDelay(const glm::ivec3& position, uint32_t delay) override { m_core.setSpawnerDelay(position, delay); }
    const BlockEntity* getBlockEntity(const glm::ivec3& position) const override { return m_core.getBlockEntity(position); }
    std::vector<glm::ivec3> loadedSpawners() const override { return m_core.loadedSpawners(); }
    std::vector<ItemStack> takeBlockEntityContents(const glm::ivec3& position) override { return m_core.takeBlockEntityContents(position); }
    BlockId getBlock(int worldX, int worldY, int worldZ) const override { return m_core.getBlock(worldX, worldY, worldZ); }
    std::optional<BlockId> getLoadedBlock(int worldX, int worldY, int worldZ) const override { return m_core.getLoadedBlock(worldX, worldY, worldZ); }
    LightSample getLight(int worldX, int worldY, int worldZ) const { return m_core.getLight(worldX, worldY, worldZ); }
    SmoothLightSample sampleLight(const glm::dvec3& position) const override { return m_core.sampleLight(position); }
    uint8_t getBlockLight(int worldX, int worldY, int worldZ) const override { return m_core.getBlockLight(worldX, worldY, worldZ); }
    int getSurfaceY(int worldX, int worldZ) const override { return m_core.getSurfaceY(worldX, worldZ); }
    bool hasSkyAccess(int worldX, int worldY, int worldZ) const override { return m_core.hasSkyAccess(worldX, worldY, worldZ); }
    PrecipitationType precipitationAt(int worldX, int worldY, int worldZ) const override { return m_core.precipitationAt(worldX, worldY, worldZ); }
    Biome biomeAt(int worldX, int worldZ) const override { return m_core.biomeAt(worldX, worldZ); }
    CaveBiome caveBiomeAt(int worldX, int worldY, int worldZ) const override { return m_core.caveBiomeAt(worldX, worldY, worldZ); }
#ifdef MINECRAFTC_HEAVEN_TEST_QUERIES
    int heavenBiomePaletteIndex(int worldX, int worldZ) const { return m_core.heavenBiomePaletteIndex(worldX, worldZ); }
#endif
    std::optional<glm::ivec2> locateBiome(Biome biome, int worldX, int worldZ) const { return m_core.locateBiome(biome, worldX, worldZ); }
    std::optional<glm::ivec3> locateStructure(StructureType type, int worldX, int worldZ) const { return m_core.locateStructure(type, worldX, worldZ); }
    glm::dvec3 findSafeSpawn(int maximumRadius = 512) const override { return m_core.findSafeSpawn(maximumRadius); }
    std::vector<WorldGenerator::VillageSpawnRequest> villageSpawnsForChunk(int chunkX, int chunkZ) const override { return m_core.villageSpawnsForChunk(chunkX, chunkZ); }
    bool placePlayerBlock(glm::ivec3 p, BlockId id) override { return m_core.placePlayerBlock(p, id); }
    uint64_t circuitGraphVisits() const override { return m_core.circuitGraphVisits(); }
    size_t timerPressure(int cx, int cz) const override { return m_core.timerPressure(cx, cz); }
    auto scheduledSnapshot() const { return m_core.scheduledSnapshot(); }
    size_t boundaryWaitCount() const override { return m_core.boundaryWaitCount(); }
    QueryState queryState(int x, int y, int z) const { return m_core.queryState(x, y, z); }
    QueryState chunkState(int cx, int cz) const { return m_core.chunkState(cx, cz); }
    auto& simulationTrace() { return m_core.simulationTrace(); }
    const BlockUpdateScheduler::Trace& simulationTrace() const override { return m_core.simulationTrace(); }
    size_t queuedUpdates() const override { return m_core.queuedUpdates(); }
    uint64_t topologyHits() const override { return m_core.topologyHits(); }
    uint64_t topologyBuilds() const override { return m_core.topologyBuilds(); }
    const BlockUpdateScheduler::Stats& updateStats() const override { return m_core.updateStats(); }
    void setBlock(int worldX, int worldY, int worldZ, BlockId id) override { m_core.setBlock(worldX, worldY, worldZ, id); }
    void touchRedstoneOre(const glm::ivec3& position) override { m_core.touchRedstoneOre(position); }
    bool placeRedstone(const glm::ivec3& position, BlockId block) override { return m_core.placeRedstone(position, block); }
    bool interactRedstone(const glm::ivec3& position) override { return m_core.interactRedstone(position); }
    const std::vector<Redstone::PistonMotion>& pistonMotions() const override { return m_core.pistonMotions(); }
    bool pistonReserved(const glm::ivec3& p) const override { return m_core.pistonReserved(p); }
    std::vector<BlockCollisionBox> collisionBoxesAt(const glm::ivec3& p) const override { return m_core.collisionBoxesAt(p); }
    bool redstoneTickPending() const override { return m_core.redstoneTickPending(); }
    const NaturalStats& naturalStats() const override { return m_core.naturalStats(); }
    void setTransactionSink(TransactionSink sink) override { m_core.setTransactionSink(std::move(sink)); }
    bool placeDoor(const glm::ivec3& bottom, DoorState state) override { return m_core.placeDoor(bottom, state); }
    bool setDoorOpen(const glm::ivec3& position, bool open, bool villager = false) override { return m_core.setDoorOpen(position, open, villager); }
    bool interactDoor(const glm::ivec3& position) override { return m_core.interactDoor(position); }
    bool placeButton(const glm::ivec3& position, ButtonState state) override { return m_core.placeButton(position, state); }
    bool activateButton(const glm::ivec3& position) override { return m_core.activateButton(position); }
    void activateButtonsAtArrow(const glm::dvec3& position) override { m_core.activateButtonsAtArrow(position); }
    bool supportsFace(const glm::ivec3& position, FaceDir outward) const { return m_core.supportsFace(position, outward); }
    std::vector<glm::ivec3> takeFallingBlocks() override { return m_core.takeFallingBlocks(); }
    void recordWorkstationSound(glm::ivec3 position, uint8_t kind) override { m_core.recordWorkstationSound(position, kind); }
    bool placeBed(const glm::ivec3& foot, BedDirection direction) override { return m_core.placeBed(foot, direction); }
    std::optional<glm::ivec3> validBedFoot(const glm::ivec3& position) const override { return m_core.validBedFoot(position); }
    bool replicaMode() const override { return m_core.replicaMode(); }
    void setBlockMutationCallback(std::function<void(int, int, uint64_t, uint32_t, BlockId, bool)> callback) override { m_core.setBlockMutationCallback(std::move(callback)); }
    std::optional<std::vector<BlockOverride>> copyKnownOverrides(int x, int z) const override { return m_core.copyKnownOverrides(x, z); }
    std::optional<RaycastHit> raycast(const glm::dvec3& origin, const glm::vec3& direction, float maxDistance) const override { return m_core.raycast(origin, direction, maxDistance); }
#ifdef MINECRAFTC_HEAVEN_TEST_QUERIES
    std::optional<glm::dvec3> heavenSkywayDestination(const glm::ivec3& core, bool upward) const { return m_core.heavenSkywayDestination(core, upward); }
#endif
#ifdef MINECRAFTC_HEAVEN_TEST_QUERIES
    bool isHeavenSkywayCore(const glm::ivec3& core) const { return m_core.isHeavenSkywayCore(core); }
#endif
#ifdef MINECRAFTC_HEAVEN_TEST_QUERIES
    std::optional<glm::dvec3> starstepDestination(const glm::dvec3& origin, const glm::vec3& direction, float maxDistance = 96.0f) const { return m_core.starstepDestination(origin, direction, maxDistance); }
#endif
    std::span<const Chunk* const> getActiveChunks() const override { return m_core.getActiveChunks(); }
    std::span<const Chunk* const> getSimulationChunks() const override { return m_core.getSimulationChunks(); }
    bool isGeneratedAt(int worldX, int worldZ) const override { return m_core.isGeneratedAt(worldX, worldZ); }
#ifdef MINECRAFTC_HEAVEN_TEST_QUERIES
    bool isHeaven() const override { return m_core.isHeaven(); }
#endif

    void waitForTasks() {
        streaming.m_streamer.waitForTasks();
        presentation.m_meshes.waitForTasks();
        presentation.m_lod.waitForTasks();
    }

    // ── Thread pool ──────────────────────────────────────────────────
    void setThreadPool(ThreadPool* pool);
    void setSaveStore(IWorldStorage* store) {
        m_boundStore = store;
        m_core.bindStorage(store);
        streaming.m_streamer.setSaveStore(store);
        presentation.m_lod.setSaveStore(store);
    }
    bool hasGenerationWorkers() const { return m_pool != nullptr; }
    void setReplicaMode(bool enabled);
    void openDimension(IWorldStorage* store, uint64_t seed, WorldType type,
                       DimensionId id, Plugins::GenerationConfig generation);
    // Reuse the currently bound store for a new seed or a reload.
    void resetForNewSeed(uint64_t newSeed,
                         WorldType worldType = WorldType::Normal,
                         DimensionId dimension = DimensionId::Overworld,
                         Plugins::GenerationConfig config = {});

    bool takePrefetchedChunkEntities(int cx, int cz, ChunkEntityLoadData& out) override {
        return streaming.m_streamer.takePrefetchedChunkEntities(cx, cz, out);
    }

    uint64_t streamingRevision() const override { return streaming.m_streamer.streamingRevision(); }

private:
    ThreadPool* m_pool = nullptr;
    IWorldStorage* m_boundStore = nullptr;
    void invalidateTogether(int cx, int cz) { presentation.queueAtomicChunkMesh(cx, cz); }
    void releaseRetiringMesh(Chunk& chunk) {
        presentation.m_atomicMeshes.erase({chunk.cx, chunk.cz});
        presentation.m_meshes.releaseChunkMesh(&chunk);
    }
};
