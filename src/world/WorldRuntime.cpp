#include "world/WorldRuntime.h"

#include "plugins/GenerationValidation.h"
#include "game/DimensionRules.h"
#include "threading/ParallelRead.h"
#include "debug/Log.h"
#include "world/WorldStorage.h"

WorldRuntime::WorldRuntime(ContentContext content)
    : m_core(std::move(content)), streaming(m_core, m_core.m_chunks, m_core.m_generator,
          [this](int distance) { m_core.prepareStreaming(distance); }),
      presentation(m_source, m_core.m_chunks),
      replication(m_core.m_chunks, m_core.lightingForReplica(), m_core.replicaEnabled(),
          [this](auto motions) { m_core.installMotions(std::move(motions)); },
          [this](int x, int z) { presentation.queueAtomicChunkMesh(x, z); }) {
    m_core.m_releaseMesh = [this](Chunk& chunk) { releaseRetiringMesh(chunk); };
    m_core.m_invalidateMesh = [this](int x,int z) { invalidateTogether(x,z); };
    streaming.m_streamer.setPresentationStatus([this](const Chunk& chunk) {
        const auto& state = presentation.meshState(chunk);
        return ChunkStreamer::PresentationStatus{state.meshInProgress.load(), state.meshReady.load()};
    });
    m_core.onCycle([](uint64_t tick, glm::ivec3 p) {
        LOG_WARN("Repeated circuit state at tick " << tick << " position "
                 << p.x << ',' << p.y << ',' << p.z);
    });
    presentation.m_lod.reset(&m_core.m_generator);
}

void WorldRuntime::resetForNewSeed(
    uint64_t newSeed, WorldType worldType, DimensionId dimension,Plugins::GenerationConfig config) {
    openDimension(m_boundStore, newSeed, worldType, dimension, std::move(config));
}

void WorldRuntime::openDimension(IWorldStorage* store, uint64_t newSeed, WorldType worldType,
                                 DimensionId dimension, Plugins::GenerationConfig config) {
    if(dimension!=DimensionId::Overworld&&config==Plugins::GenerationConfig{})
        config=Plugins::dimensionContent(dimension, m_core.m_content.state()).generation;
    Plugins::validateGeneration(config,static_cast<uint32_t>(dimension), m_core.m_content.state());
    waitForTasks();
    presentation.m_meshes.releaseAllMeshes();
    presentation.m_atomicMeshes.clear();
    presentation.m_lod.reset(nullptr);
    // Flush the streaming cache lane while chunk snapshots are still owned by
    // the store; the next world must not inherit a half-written cache chain.
    streaming.m_streamer.clear();
    setSaveStore(store);
    streaming.m_streamer.setExternalSnapshots(false);
    streaming.m_streamer.setRenderDistanceLimit(std::numeric_limits<int>::max());
    replication.reset();
    m_core.resetBlocks(newSeed, worldType, dimension, std::move(config));
    presentation.m_lod.reset(&m_core.m_generator);
}

WorldRuntime::~WorldRuntime() {
    waitForTasks();
    presentation.m_meshes.releaseAllMeshes();
    presentation.m_lod.releaseGpuMeshes();
}

void WorldRuntime::setReplicaMode(bool enabled) {
    if (enabled != replicaMode()) {
        replication.reset();
        presentation.m_atomicMeshes.clear();
    }
    m_core.changeReplicaMode(enabled);
    streaming.m_streamer.setExternalSnapshots(enabled);
    streaming.m_streamer.setRenderDistanceLimit(enabled ? 16 : std::numeric_limits<int>::max());
}

void WorldRuntime::setThreadPool(ThreadPool* pool) {
    if (pool == m_pool) return;
    waitForTasks();
    SimulationExecutor executor;
    if (pool) {
        executor.parallel = [pool](size_t count, size_t grain, const SimulationExecutor::Read& fn) {
            ParallelRead::run(pool, count, grain, fn);
        };
        executor.available = [pool] { return pool->idle() ? pool->threadCount() : size_t{0}; };
        executor.submit = [pool](auto job) { return pool->enqueue(std::move(job)); };
    }
    m_core.bindExecutor(std::move(executor));
    m_pool = pool;
    presentation.m_meshes.setThreadPool(pool);
    streaming.m_streamer.setThreadPool(pool);
    presentation.m_lod.setThreadPool(pool);
}
