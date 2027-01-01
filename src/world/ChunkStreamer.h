#pragma once

#include "threading/TaskGroup.h"
#include <algorithm>
#include <exception>
#include <stdexcept>

#include <atomic>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <glm/glm.hpp>
#include <limits>
#include <mutex>
#include <optional>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#include "Config.h"
#include "game/ChunkSaveData.h"
#include "world/RegionGenerationData.h"

class Chunk;
class ChunkStore;
class IWorldStorage;
class ThreadPool;
class WorldGenerator;

#include "world/ChunkLifecycle.h"

#include "world/StreamingProgress.h"

// A single low-priority I/O lane keeps filesystem work off the gameplay
// thread and prevents cache bursts from stealing all terrain workers.
class ChunkIoQueue {
public:
    ChunkIoQueue() : m_worker([this] { run(); }) {}
    ~ChunkIoQueue() { stop(); }

    ChunkIoQueue(const ChunkIoQueue&) = delete;
    ChunkIoQueue& operator=(const ChunkIoQueue&) = delete;

    void enqueue(std::function<void()> task) {
        {
            std::lock_guard lock(m_mutex);
            if (m_stopping) return;
            m_tasks.push_back(std::move(task));
        }
        m_wake.notify_one();
    }

    void drain() {
        std::unique_lock lock(m_mutex);
        m_done.wait(lock, [this] { return m_tasks.empty() && m_active == 0; });
    }

    void stop() {
        {
            std::lock_guard lock(m_mutex);
            if (m_stopping) return;
            m_stopping = true;
        }
        m_wake.notify_all();
        if (m_worker.joinable()) m_worker.join();
    }

private:
    void run() {
        while (true) {
            std::function<void()> task;
            {
                std::unique_lock lock(m_mutex);
                m_wake.wait(lock, [this] { return m_stopping || !m_tasks.empty(); });
                if (m_stopping && m_tasks.empty()) return;
                task = std::move(m_tasks.front());
                m_tasks.pop_front();
                ++m_active;
            }
            try { task(); } catch (...) { /* cache work is recoverable */ }
            {
                std::lock_guard lock(m_mutex);
                --m_active;
            }
            m_done.notify_all();
        }
    }

    std::mutex m_mutex;
    std::condition_variable m_wake;
    std::condition_variable m_done;
    std::deque<std::function<void()>> m_tasks;
    size_t m_active = 0;
    bool m_stopping = false;
    // Declaration order is initialization order: run() must see initialized
    // queue state as soon as the worker starts, even during construction.
    std::thread m_worker;
};

// Owns the chunk streaming and generation pipeline: the desired-chunk set
// around the player, bounded load/unload per update, the async region and
// singleton generation dispatch, completion application (pending blocks,
// saved overrides, block entities), initial-generation wait, progress
// reporting, and base-cache persistence. Block access and lighting/persistence
// side effects go through the owning World; the chunk lock is the
// ChunkStore's, taken per pass.
struct StreamingInterest {
    int chunkX = 0;
    int chunkZ = 0;
    int radius = 2;
    bool operator==(const StreamingInterest& other) const {
        return chunkX == other.chunkX && chunkZ == other.chunkZ && radius == other.radius;
    }
};

class ChunkStreamer {
public:
    struct PresentationStatus { bool busy = false, ready = false; };
private:
    std::function<PresentationStatus(const Chunk&)> m_status;
    PresentationStatus status(const Chunk& chunk) const {
        return m_status ? m_status(chunk) : PresentationStatus{};
    }
public:
    void setPresentationStatus(std::function<PresentationStatus(const Chunk&)> query) {
        m_status = std::move(query);
    }
    ChunkStreamer(IChunkStreamingWorld& world, ChunkStore& chunks,
                  WorldGenerator& generator)
        : m_world(world), m_chunks(chunks), m_generator(generator) {}
    ~ChunkStreamer();

    // Called after worker drainage / reset when changing authority roles.
    void setExternalSnapshots(bool enabled) { m_externalSnapshots = enabled; }
    void setRenderDistance(int distance) {
        if (distance < 0 || distance > 16) throw std::invalid_argument("Invalid render distance");
        m_renderDistance = distance;
        m_interest.changed = true;
    }
    int renderDistance() const {
        return std::min(m_renderDistance ? *m_renderDistance : Config::RENDER_DISTANCE,
                        m_renderDistanceLimit);
    }
    void setRenderDistanceLimit(int limit) { m_renderDistanceLimit = limit; m_interest.changed = true; }
    void waitForTasks() { m_tasks.wait(); }
    void setThreadPool(ThreadPool* pool) {
        if (m_threadPool != pool) waitForTasks();
        m_threadPool = pool;
    }
    void setSaveStore(IWorldStorage* store) { m_saveStore = store; }

    // The local render target remains independent of guest interests. All
    // interests share the existing bounded load/generation/retirement budgets.
    void setLocalRenderEnabled(bool enabled) {
        if (m_localRenderEnabled != enabled) { m_localRenderEnabled = enabled; m_interest.changed = true; }
    }
    void setAdditionalInterests(std::vector<StreamingInterest> interests) {
        m_interest.set(std::move(interests));
    }

    // Update chunk loading/unloading around the player position.
    void update(const glm::dvec3& playerPosition, int loadBudgetOverride = 0,
                const glm::dvec3& playerVelocity = glm::dvec3(0.0),
                int simulationDistance = -1);

    // Enqueue terrain generation. Groups ungenerated chunks into N×N regions
    // for perfect cross-chunk continuity; remaining singletons use the old
    // path. Loading permits a larger worker-count budget.
    void enqueueGeneration(bool loading = false);

    // Check for newly-generated chunks and apply any pending cross-region
    // tree leaves that were waiting for those chunks to finish.
    void processCompletedGenerations(
        bool rebuildLightingNow = true,
        double mainThreadBudgetMs = Config::STREAMING_MAIN_BUDGET_MS);

    // Spin-wait for initial chunk generation (called once on first startGame).
    void waitForInitialGeneration(int maxWaitMs = 150);

    StreamingProgress generationProgress() const;
    StreamingProgress loadingProgress() const;
    void persistGeneratedChunks();
    bool takePrefetchedChunkEntities(int cx, int cz, ChunkEntityLoadData& out);
    uint64_t streamingRevision() const { return m_streamingRevision; }
    bool streamingTargetReady() const {
        return m_visibleChunksVisited >= m_visibleChunkCount &&
               !m_streamCleanupPending;
    }
    int centerChunkX() const { return m_interest.centerX; }
    int centerChunkZ() const { return m_interest.centerZ; }
    int meshChunksPerFrame() const { return m_chunksPerFrame; }

    // Drop streaming and generation state (seed reset / teardown). The
    // streaming revision bumps so dependents observe the world change.
    void clear();

    // Apply queued pending blocks to a newly-generated chunk.
    // Caller must hold the ChunkStore lock.
    bool applyPendingBlocksUnlocked(int cx, int cz, ChunkStore& store);

private:
    struct PairHash {
        size_t operator()(const std::pair<int,int>& p) const {
            // Shift through uint64_t: left-shifting a negative int64_t is UB.
            return std::hash<uint64_t>{}(
                (static_cast<uint64_t>(static_cast<uint32_t>(p.first)) << 32) |
                static_cast<uint32_t>(p.second));
        }
    };

    IChunkStreamingWorld& m_world;
    ChunkStore& m_chunks;
    WorldGenerator& m_generator;
    TaskGroup m_tasks;
    ThreadPool* m_threadPool = nullptr;
    IWorldStorage* m_saveStore = nullptr;

    struct InterestPolicy {
        std::vector<StreamingInterest> guests;
        int centerX = 0;
        int centerZ = 0;
        bool changed = false;
        void set(std::vector<StreamingInterest> interests);
        int priorityDistance(int chunkX, int chunkZ) const;
    } m_interest;

    int m_chunksPerFrame = 16;  // First frame loads more
    bool m_firstUpdate = true;
    bool m_localRenderEnabled = true;
    bool m_externalSnapshots = false;
    std::optional<int> m_renderDistance;
    int m_renderDistanceLimit = std::numeric_limits<int>::max();
    int m_streamCenterChunkX = std::numeric_limits<int>::max();
    int m_streamCenterChunkZ = std::numeric_limits<int>::max();
    int m_streamRenderDistance = -1;
    glm::dvec2 m_lastHorizontal{0.0};
    glm::ivec2 m_prefetchStep{0};
    std::vector<std::pair<int,int>> m_desiredChunks;
    std::unordered_set<uint64_t> m_desiredChunkSet;
    std::unordered_set<uint64_t> m_visibleChunkSet;
    int m_simulationDistance=-1;
    std::unordered_set<uint64_t> m_simulationSet;
    size_t m_visibleChunkCount = 0;
    std::unordered_set<uint64_t> m_warmChunkSet;
    std::unordered_set<uint64_t> m_boundaryLightingChunks;
    std::deque<std::pair<int, int>> m_warmChunkOrder;
    size_t m_streamCursor = 0;
    size_t m_visibleChunksVisited = 0;
    bool m_streamCleanupPending = false;
    uint64_t m_streamingRevision = 0;
    uint64_t m_streamEpoch = 0;
    struct CacheCompletion {
        int cx = 0;
        int cz = 0;
        uint64_t epoch = 0;
        bool hit = false;
        std::vector<uint16_t> blocks;
        std::vector<BlockOverride> overrides;
        std::vector<PersistedBlockEntity> blockEntities;
        std::vector<SavedBlockTick> ticks;
        ChunkEntityLoadData population;
        std::vector<RegionGenerationData::PendingBlock> pluginStructures;
    };
    struct CacheWriteCompletion {
        int cx = 0;
        int cz = 0;
        uint64_t epoch = 0;
        bool success = false;
    };
    struct CacheLane {
        std::deque<CacheCompletion> reads;
        std::deque<CacheWriteCompletion> writes;
        std::unordered_map<std::pair<int, int>, ChunkEntityLoadData, PairHash>
            prefetched;
        size_t hits = 0;
        size_t misses = 0;

        std::atomic<int> readsInFlight{0};
        std::atomic<int> writesInFlight{0};
        std::mutex mutex;
        ChunkIoQueue io;

        void clear() {
            std::lock_guard lock(mutex);
            reads.clear();
            writes.clear();
            prefetched.clear();
            hits = misses = 0;
        }
    } m_cache;

    struct GenerationQueue {
        std::atomic<int> inFlight{0};
        std::mutex mutex;
        std::exception_ptr error;
        std::deque<std::pair<int, int>> ready;

        void push(int x, int z) {
            std::lock_guard lock(mutex);
            ready.emplace_back(x, z);
        }

        void fail() {
            std::lock_guard lock(mutex);
            if (!error) error = std::current_exception();
        }

        void clear() {
            std::lock_guard lock(mutex);
            ready.clear();
            error = nullptr;
        }
    } m_generation;

    // ── Pending block queue ───────────────────────────────────────────
    // Cross-region tree leaves that need to be applied when the target
    // chunk finishes generation. Keyed by target chunk coordinates.
    using PendingBlockVec = std::vector<RegionGenerationData::PendingBlock>;
    std::unordered_map<std::pair<int,int>, PendingBlockVec, PairHash>
        m_pendingBlocks;

    static uint64_t packedChunkKey(int cx, int cz) {
        return (static_cast<uint64_t>(static_cast<uint32_t>(cx)) << 32) |
               static_cast<uint32_t>(cz);
    }

    void enqueueCacheReads();
    void processCacheCompletions();
    void processCacheWriteCompletions();
    void drainCacheWrites();
    void queueBaseCacheWrite(Chunk* chunk);
    void queueBaseCacheWriteUnlocked(Chunk* chunk);
};
