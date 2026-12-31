#pragma once

#include "world/World.h"
#include "world/WorldStorage.h"
#include "world/WorldStreaming.h"
#include "world/WorldReplication.h"
#include "world/WorldPresentation.h"

// Members stop before their borrowed simulation state is destroyed.
class WorldRuntime final : public World {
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
        uint64_t currentFluidTick() const override { return owner.fluidTick(); }
    } m_source{*this};

public:
    WorldStreaming streaming;
    WorldPresentation presentation;
    WorldReplication replication;

    explicit WorldRuntime(ContentContext content = {});
    ~WorldRuntime() override;

    WorldRuntime(const WorldRuntime&) = delete;
    WorldRuntime& operator=(const WorldRuntime&) = delete;

    void waitForTasks() {
        streaming.m_streamer.waitForTasks();
        presentation.m_meshes.waitForTasks();
        presentation.m_lod.waitForTasks();
    }

    // ── Thread pool ──────────────────────────────────────────────────
    void setThreadPool(ThreadPool* pool);
    void setSaveStore(IWorldStorage* store) {
        m_boundStore = store;
        bindStorage(store);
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
    // A streaming owner must retire through its I/O and mesh fences.
    using World::generateChunk;
    using World::unloadChunk;
    ThreadPool* m_pool = nullptr;
    IWorldStorage* m_boundStore = nullptr;
    void invalidateTogether(int cx, int cz) override { presentation.queueAtomicChunkMesh(cx, cz); }
    void releaseRetiringMesh(Chunk& chunk) override {
        presentation.m_atomicMeshes.erase({chunk.cx, chunk.cz});
        presentation.m_meshes.releaseChunkMesh(&chunk);
    }
};
