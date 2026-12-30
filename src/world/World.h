#pragma once

#include "world/WorldBlocks.h"
#include "world/WorldStreaming.h"
#include "world/WorldPresentation.h"

// Base order keeps block data alive until presentation and streaming stop.
// Consumers borrow the individual contracts, never a service locator.
class World final : public WorldBlocks, public WorldStreaming, public WorldPresentation {
public:
    World();
    ~World() override;

    World(const World&) = delete;
    World& operator=(const World&) = delete;

    // ── Thread pool ──────────────────────────────────────────────────
    void setThreadPool(ThreadPool* pool) {
        bindWorkers(pool);
        m_meshes.setThreadPool(pool);
        m_streamer.setThreadPool(pool);
        m_lod.setThreadPool(pool);
    }
    void setSaveStore(IWorldStorage* store) {
        bindStorage(store);
        m_streamer.setSaveStore(store);
        m_lod.setSaveStore(store);
    }
    bool hasGenerationWorkers() const { return workers() != nullptr; }
    void setReplicaMode(bool enabled);
    // Clear all chunks and recreate the generator with a new seed/type.
    // Next update() + getChunk() calls regenerate the world from scratch.
    void resetForNewSeed(uint64_t newSeed,
                         WorldType worldType = WorldType::Normal,
                         DimensionId dimension = DimensionId::Overworld,
                         Plugins::GenerationConfig config = {});

    std::optional<ChunkEntityLoadData>
    takePrefetchedChunkEntities(int cx, int cz) override {
        return m_streamer.takePrefetchedChunkEntities(cx, cz);
    }

    uint64_t streamingRevision() const override { return m_streamer.streamingRevision(); }

private:
    void prepareWindow(int distance) override { prepareStreaming(distance); }
    void releaseRetiringMesh(Chunk& chunk) override { m_meshes.releaseChunkMesh(&chunk); }
    // ChunkMeshPipeline reads the streaming cursor state for near-to-far
    // mesh prioritization.
    int centerChunkX() const override { return m_streamer.centerChunkX(); }
    int centerChunkZ() const override { return m_streamer.centerChunkZ(); }
    int meshChunksPerFrame() const override { return m_streamer.meshChunksPerFrame(); }
};
