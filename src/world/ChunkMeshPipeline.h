#pragma once

#include "threading/TaskGroup.h"

#include <cstddef>
#include <cstdint>
#include <set>
#include <utility>

#include "Config.h"
#include "world/Block.h"
#include "world/ChunkMeshState.h"
#include <unordered_map>
#include "world/BlockLightLogic.h"

class Chunk;
class ChunkStore;
class IChunkMeshDevice;
class ThreadPool;
class WorldGenerator;

class IMeshSource {
public:
    virtual ~IMeshSource() = default;
    virtual bool redstoneTickPending() const = 0;
    virtual BlockId getBlock(int, int, int) const = 0;
    virtual LightSample getLight(int, int, int) const = 0;
    virtual const WorldGenerator& generator() const = 0;
    virtual int renderDistance() const = 0;
    virtual int centerChunkX() const = 0;
    virtual int centerChunkZ() const = 0;
    virtual int meshChunksPerFrame() const = 0;
    virtual uint64_t currentFluidTick() const = 0;
};

// Owns the async chunk mesh pipeline: dirty-chunk collection, worker
// dispatch, revision-checked GPU upload, synchronous fallback building, and
// GPU mesh release/restore around context loss. Block/light sampling goes
// through the owning World; the chunk lock is the ChunkStore's, taken per
// collection pass.
class ChunkMeshPipeline {
public:
    ChunkMeshPipeline(const IMeshSource& world, ChunkStore& chunks)
        : m_world(world), m_chunks(chunks) {}

    const ChunkMeshState& meshState(const Chunk& chunk) const {
        static const ChunkMeshState empty;
        const auto it = m_slots.find(&chunk);
        return it == m_slots.end() ? empty : it->second;
    }
    ChunkMeshState& prepareMesh(Chunk& chunk) { return slot(&chunk); }
    void waitForTasks() { m_tasks.wait(); }
    void setThreadPool(ThreadPool* pool) {
        if (m_threadPool != pool) waitForTasks();
        m_threadPool = pool;
    }

    // Enqueue mesh builds for dirty chunks (async via thread pool).
    void enqueueMeshBuilds(
        int maxInFlight = Config::CHUNK_MESH_TASKS_IN_FLIGHT);

    // Check for completed async mesh builds and upload them to GPU.
    // maxUploads caps uploads per frame to avoid pipeline stalls.
    void processCompletedMeshes(IChunkMeshDevice* renderer, int maxUploads = 4,
                                size_t maxUploadBytes =
                                    Config::MESH_UPLOAD_BYTES_PER_FRAME);

    // Synchronous build (for first frame or when thread pool unavailable).
    void buildMeshesSync(IChunkMeshDevice* renderer, int maxCount = 16);
    void buildAtomicMeshes(IChunkMeshDevice*,const std::set<std::pair<int,int>>&);

    void invalidateGpuMeshes();
    void restoreGpuMeshes();

    // Release one chunk's GPU mesh. Caller must hold the ChunkStore lock
    // (the unload path already does); takes the per-chunk mesh mutex.
    void releaseChunkMesh(Chunk* chunk);

    // Release every loaded chunk's GPU mesh (reset / teardown). Locks.
    void releaseAllMeshes();

private:
    const IMeshSource& m_world;
    ChunkStore& m_chunks;
    std::unordered_map<const Chunk*, ChunkMeshState> m_slots;
    ChunkMeshState& slot(Chunk* chunk) { return m_slots[chunk]; }
    TaskGroup m_tasks;
    ThreadPool* m_threadPool = nullptr;
    IChunkMeshDevice* m_renderer = nullptr;
};
