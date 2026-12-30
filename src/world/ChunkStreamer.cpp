#include "world/ChunkStreamer.h"

#include <stdexcept>
#include <set>
#include <tuple>

#if !defined(MINECRAFTC_USE_NAMED_MODULES)
#include "core/RuntimeClock.h"
#endif
#include "world/WorldStorage.h"
#include "threading/ThreadPool.h"
#include "world/Chunk.h"
#include "world/ChunkMesh.h"
#include "world/ChunkStore.h"
#include "world/FluidLogic.h"
#include "world/WorldGenContext.h"
#include "world/WorldGenerator.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <thread>

#if defined(MINECRAFTC_USE_NAMED_MODULES)
import minecraftc.core.runtime_clock;
#endif

namespace {
int worldToChunk(double coordinate, int chunkSize) {
    return static_cast<int>(std::floor(coordinate / chunkSize));
}
}

ChunkStreamer::~ChunkStreamer() {
    // Cache writes contain only deterministic, recoverable terrain, but a
    // normal world switch should still finish them before the SaveStore is
    // detached.  Generation workers are drained by the existing session
    // shutdown path.
    drainCacheWrites();
}

void ChunkStreamer::drainCacheWrites() {
    // A single I/O lane may finish one write and schedule the next dirty
    // snapshot from processCacheWriteCompletions().  Drain until that chain is
    // exhausted instead of stopping after the first wave.
    for (;;) {
        m_cacheIo.drain();
        processCacheWriteCompletions();
        bool pending = m_cacheWriteTasksInFlight.load() != 0;
        if (!pending && m_saveStore != nullptr) {
            m_chunks.withShared([&](ChunkStore& store) {
                store.forEachSharedUnlocked([&](const Chunk* chunk) {
                    if (chunk->baseCacheInProgress.load() ||
                        chunk->baseCacheDirty.load())
                        pending = true;
                });
            });
        }
        if (!pending) break;
    }
}

void ChunkStreamer::clear() {
    drainCacheWrites();
    m_simulationDistance=-1;
    m_simulationSet.clear();
    m_additionalInterests.clear();
    m_interestsChanged = false;
    m_firstUpdate = true;
    m_chunksPerFrame = 16;
    m_streamCenterChunkX = std::numeric_limits<int>::max();
    m_streamCenterChunkZ = std::numeric_limits<int>::max();
    m_streamRenderDistance = -1;
    m_desiredChunks.clear();
    m_desiredChunkSet.clear();
    m_visibleChunkSet.clear();
    m_visibleChunkCount = 0;
    m_streamCursor = 0;
    m_visibleChunksVisited = 0;
    m_streamCleanupPending = false;
    m_pendingBlocks.clear();
    m_warmChunkSet.clear();
    m_boundaryLightingChunks.clear();
    m_warmChunkOrder.clear();
    {
        std::lock_guard lock(m_cacheCompletionMutex);
        m_cacheCompletions.clear();
        m_cacheWriteCompletions.clear();
    }
    {
        std::lock_guard lock(m_generationCompletionMutex);
        m_generationCompletions.clear();
        m_generationError=nullptr;
    }
    m_cacheHitCount = 0;
    m_cacheMissCount = 0;
    m_prefetchedEntities.clear();
    ++m_streamEpoch;
    ++m_streamingRevision;
}

void ChunkStreamer::queueGenerationCompletion(int cx, int cz) {
    std::lock_guard lock(m_generationCompletionMutex);
    m_generationCompletions.emplace_back(cx, cz);
}

void ChunkStreamer::setAdditionalInterests(std::vector<StreamingInterest> interests) {
    // Portal staging retains all eight actors plus one temporary landing area.
    // Generation/upload windows remain independently bounded.
    if (interests.size() > 9) throw std::invalid_argument("Too many guest streaming interests");
    for (const auto& interest : interests) {
        if (interest.radius < 2 || interest.radius > 16 ||
            std::abs(static_cast<int64_t>(interest.chunkX)) > 1875000 ||
            std::abs(static_cast<int64_t>(interest.chunkZ)) > 1875000)
            throw std::invalid_argument("Invalid guest streaming interest");
    }
    std::sort(interests.begin(), interests.end(), [](const auto& a, const auto& b) {
        return std::tie(a.chunkX, a.chunkZ, a.radius) < std::tie(b.chunkX, b.chunkZ, b.radius);
    });
    interests.erase(std::unique(interests.begin(), interests.end()), interests.end());
    if (interests != m_additionalInterests) {
        m_additionalInterests = std::move(interests);
        m_interestsChanged = true;
    }
}

int ChunkStreamer::priorityDistance(int chunkX, int chunkZ) const {
    const auto distance = [chunkX, chunkZ](int centerX, int centerZ) {
        const int64_t dx = static_cast<int64_t>(chunkX) - centerX;
        const int64_t dz = static_cast<int64_t>(chunkZ) - centerZ;
        return dx * dx + dz * dz;
    };
    int64_t result = distance(m_centerChunkX, m_centerChunkZ);
    for (const auto& interest : m_additionalInterests)
        result = std::min(result, distance(interest.chunkX, interest.chunkZ));
    // Worker priority is a signed int; clamp rather than overflowing when
    // players explore distant areas of the same world.
    return static_cast<int>(std::min<int64_t>(result, 100000000));
}

void ChunkStreamer::update(const glm::dvec3& playerPos, int loadBudgetOverride,
                           const glm::dvec3& playerVelocity,int simulationDistance) {
    if(simulationDistance < -1 || simulationDistance > 16)
        throw std::invalid_argument("Invalid simulation distance");
    const int renderDistance = std::min(Config::RENDER_DISTANCE, m_renderDistanceLimit);
    int pcx = worldToChunk(playerPos.x, Config::CHUNK_SIZE_X);
    int pcz = worldToChunk(playerPos.z, Config::CHUNK_SIZE_Z);
    m_centerChunkX = pcx;
    m_centerChunkZ = pcz;

    // Mounts and other externally driven motion can have zero velocity.
    // Keep the last heading between simulation ticks, but never infer a
    // direction from a teleport or the initial spawn.
    const glm::dvec2 position(playerPos.x, playerPos.z);
    const glm::dvec2 delta = position - m_lastHorizontal;
    m_lastHorizontal = position;
    glm::ivec2 step(0);
    if (m_localRenderEnabled && !m_externalSnapshots && simulationDistance > 0) {
        glm::dvec2 movement(playerVelocity.x, playerVelocity.z);
        if (glm::length(movement) <= 0.25 && m_streamRenderDistance >= 0) {
            if (glm::length(delta) < 0.001) step = m_prefetchStep;
            else if (glm::length(delta) <= Config::CHUNK_SIZE_X) movement = delta;
        }
        if (glm::length(movement) > 0.001) {
            const glm::dvec2 direction = glm::normalize(movement);
            const auto axis = [](double d) { return d > 0.35 ? 1 : d < -0.35 ? -1 : 0; };
            step = {axis(direction.x), axis(direction.y)};
        }
    }
    const bool targetChanged = step != m_prefetchStep || pcx != m_streamCenterChunkX ||
        pcz != m_streamCenterChunkZ ||
        renderDistance != m_streamRenderDistance || simulationDistance!=m_simulationDistance ||
        m_interestsChanged;
    if (targetChanged) {
        m_interestsChanged = false;
        m_prefetchStep = step;
        m_streamCenterChunkX = pcx;
        m_streamCenterChunkZ = pcz;
        m_streamRenderDistance = renderDistance;
        m_desiredChunks.clear();
        m_desiredChunkSet.clear();
        m_visibleChunkCount = 0;
        m_visibleChunkSet.clear();
        const int r2 = renderDistance * renderDistance;
        if (m_localRenderEnabled)
        for (int dx = -renderDistance; dx <= renderDistance; ++dx) {
            for (int dz = -renderDistance; dz <= renderDistance; ++dz) {
                if (dx * dx + dz * dz > r2) continue;
                const int cx = pcx + dx;
                const int cz = pcz + dz;
                m_desiredChunks.emplace_back(cx, cz);
                m_desiredChunkSet.insert(packedChunkKey(cx, cz));
                m_visibleChunkSet.insert(packedChunkKey(cx, cz));
            }
        }
        m_visibleChunkCount = m_desiredChunks.size();
        for (const auto& interest : m_additionalInterests) {
            for (int dx = -interest.radius; dx <= interest.radius; ++dx) {
                for (int dz = -interest.radius; dz <= interest.radius; ++dz) {
                    if (dx * dx + dz * dz > interest.radius * interest.radius) continue;
                    const int cx = interest.chunkX + dx, cz = interest.chunkZ + dz;
                    if (m_desiredChunkSet.insert(packedChunkKey(cx, cz)).second)
                        m_desiredChunks.emplace_back(cx, cz);
                }
            }
        }
        // The bounded stream covers the union. Visible-only chunks never
        // become simulated just because a display or client sees farther.
        m_simulationDistance=simulationDistance;
        m_simulationSet.clear();
        if(simulationDistance>=0) {
            const auto include=[&](int x,int z) {
                for(int dx=-simulationDistance;dx<=simulationDistance;++dx)
                    for(int dz=-simulationDistance;dz<=simulationDistance;++dz) {
                        if(dx*dx+dz*dz>simulationDistance*simulationDistance)continue;
                        const auto key=packedChunkKey(x+dx,z+dz);
                        m_simulationSet.insert(key);
                        if(m_desiredChunkSet.insert(key).second)
                            m_desiredChunks.emplace_back(x+dx,z+dz);
                    }
            };
            if(m_localRenderEnabled)include(pcx,pcz);
            for(const auto& interest:m_additionalInterests)
                include(interest.chunkX,interest.chunkZ);
        }
        std::sort(m_desiredChunks.begin(), m_desiredChunks.end(),
            [this](const auto& a, const auto& b) {
                const int da = priorityDistance(a.first, a.second);
                const int db = priorityDistance(b.first, b.second);
                return da != db ? da < db : a < b;
            });

        // Append only the new frontier after the required targets. At a
        // diagonal either axis can cross first. These chunks never enter
        // the simulation set or contribute to visible loading progress.
        const auto prefetch = [&](int sx, int sz) {
            if (sx == 0 && sz == 0) return;
            const int radius = simulationDistance;
            for (int dx = -radius; dx <= radius; ++dx) {
                for (int dz = -radius; dz <= radius; ++dz) {
                    if (dx * dx + dz * dz > radius * radius) continue;
                    const int x = dx + sx, z = dz + sz;
                    if (x * x + z * z <= radius * radius) continue;
                    if (m_desiredChunkSet.insert(packedChunkKey(pcx + x, pcz + z)).second)
                        m_desiredChunks.emplace_back(pcx + x, pcz + z);
                }
            }
        };
        prefetch(step.x, step.y);
        if (step.x && step.y) {
            prefetch(step.x, 0);
            prefetch(0, step.y);
        }
        m_streamCursor = 0;
        m_visibleChunksVisited = 0;
        m_streamCleanupPending = true;
        ++m_streamEpoch;
    }

    bool activeChanged = targetChanged;
    if (m_streamCleanupPending) {
        m_chunks.withUnique([&](ChunkStore& store) {
            std::vector<std::pair<int,int>> toRemove;
            toRemove.reserve(Config::CHUNK_UNLOADS_PER_FRAME);
            int warmRetirements = 0;
            bool cleanupRemaining = false;
            store.forEachUniqueUnlocked([&](Chunk* chunk) {
                const std::pair<int,int> key{chunk->cx, chunk->cz};
                if (m_desiredChunkSet.count(
                        packedChunkKey(key.first, key.second)) != 0)
                    return;
                if (m_warmChunkSet.count(packedChunkKey(key.first, key.second)) != 0)
                    return;
                if(m_world.chunkPinned(key.first,key.second)) {cleanupRemaining=true;return;}
                if (chunk->meshInProgress.load() ||
                    chunk->generationInProgress.load() ||
                    chunk->cacheReadInProgress.load() ||
                    chunk->baseCacheInProgress.load())
                    cleanupRemaining = true;
                else if (const bool warmEligible = chunk->generated.load() &&
                         std::abs(key.first - pcx) <= renderDistance + 2 &&
                         std::abs(key.second - pcz) <= renderDistance + 2 &&
                         static_cast<int>(m_warmChunkOrder.size()) <
                             Config::CHUNK_WARM_CACHE_LIMIT;
                         warmEligible && warmRetirements +
                             static_cast<int>(toRemove.size()) <
                                 Config::CHUNK_UNLOADS_PER_FRAME) {
                    // Keep a small CPU-only hysteresis ring for short
                    // backtracks.  GPU handles are released, and the dirty
                    // flag causes a safe rebuild when the chunk is promoted.
                    m_world.retireChunkUnlocked(*chunk, true);
                    const uint64_t packed = packedChunkKey(key.first, key.second);
                    m_warmChunkSet.insert(packed);
                    m_warmChunkOrder.push_back(key);
                    ++warmRetirements;
                    activeChanged = true;
                }
                else if (warmEligible) {
                    cleanupRemaining = true;
                }
                else if (warmRetirements + static_cast<int>(toRemove.size()) <
                         Config::CHUNK_UNLOADS_PER_FRAME)
                    toRemove.push_back(key);
                else
                    cleanupRemaining = true;
            });
            for (const auto& key : toRemove) {
                Chunk* chunk = store.findUnlocked(key.first, key.second);
                if (chunk == nullptr) continue;
                // Retained chunks keep their derived light. Unloading an
                // out-of-range neighbor does not change world blocks, and
                // invalidating the boundary strip here caused a synchronous
                // relight whenever the player crossed a 16-block boundary.
                if(m_world.chunkPinned(key.first,key.second)) {cleanupRemaining=true;continue;}
                m_world.retireChunkUnlocked(*chunk, false);
                m_prefetchedEntities.erase(key);
                m_boundaryLightingChunks.erase(
                    packedChunkKey(key.first, key.second));
                activeChanged = true;
            }
            while (static_cast<int>(m_warmChunkOrder.size()) >
                   Config::CHUNK_WARM_CACHE_LIMIT) {
                const auto key = m_warmChunkOrder.front();
                m_warmChunkOrder.pop_front();
                m_warmChunkSet.erase(packedChunkKey(key.first, key.second));
                Chunk* chunk = store.findUnlocked(key.first, key.second);
                if (chunk == nullptr) continue;
                if(m_world.chunkPinned(key.first,key.second)) {m_warmChunkSet.insert(packedChunkKey(key.first,key.second));m_warmChunkOrder.push_back(key);cleanupRemaining=true;break;}
                m_world.retireChunkUnlocked(*chunk, false);
                m_prefetchedEntities.erase(key);
                m_boundaryLightingChunks.erase(
                    packedChunkKey(key.first, key.second));
                activeChanged = true;
            }
            m_streamCleanupPending = cleanupRemaining;
        });
    }

    const int loadBudget = loadBudgetOverride > 0 ? loadBudgetOverride :
        (m_firstUpdate ? Config::INITIAL_CHUNK_LOADS_PER_FRAME
                       : Config::CHUNK_LOADS_PER_FRAME);
    m_firstUpdate = false;
    m_chunksPerFrame = Config::CHUNK_LOADS_PER_FRAME;
    int loaded = 0;
    while (m_streamCursor < m_desiredChunks.size() && loaded < loadBudget) {
        const auto key = m_desiredChunks[m_streamCursor++];
        if (m_visibleChunkSet.count(packedChunkKey(key.first, key.second)))
            ++m_visibleChunksVisited;
        if (!m_chunks.contains(key.first, key.second)) {
            m_chunks.get(key.first, key.second);
            ++loaded;
            activeChanged = true;
        } else if (m_warmChunkSet.erase(packedChunkKey(key.first, key.second)) != 0) {
            m_warmChunkOrder.erase(std::remove(
                m_warmChunkOrder.begin(), m_warmChunkOrder.end(), key),
                m_warmChunkOrder.end());
            if (Chunk* chunk = m_chunks.find(key.first, key.second)) {
                chunk->lifecycle = chunk->generated.load()
                    ? Chunk::LifecycleState::WaitingForMesh
                    : Chunk::LifecycleState::Requested;
                chunk->markDirty();
            }
            activeChanged = true;
        }
    }

    if (activeChanged) {
        // With explicit simulation interests, a pending retirement must
        // not promote the entire simulation and prefetch set to rendering.
        // Legacy callers retain visibility until the save handoff.
        m_chunks.rebuildActiveChunks(
            pcx, pcz, simulationDistance < 0 && m_streamCleanupPending &&
                m_localRenderEnabled && m_additionalInterests.empty()
                ? nullptr : &m_visibleChunkSet,
            simulationDistance>=0 ? &m_simulationSet : m_streamCleanupPending ? nullptr :
                (m_additionalInterests.empty() ? &m_visibleChunkSet : &m_desiredChunkSet));
        ++m_streamingRevision;
    }
}

void ChunkStreamer::enqueueCacheReads() {
    if (m_externalSnapshots) return;
    const int available = Config::CHUNK_CACHE_READ_TASKS_IN_FLIGHT -
        m_cacheReadTasksInFlight.load();
    if (available <= 0) return;

    std::vector<std::pair<int, int>> candidates;
    m_chunks.withShared([&](ChunkStore& store) {
        for (const auto& key : m_desiredChunks) {
            const Chunk* chunk = store.findUnlocked(key.first, key.second);
            if (chunk == nullptr || chunk->generated.load() ||
                chunk->cacheChecked.load() || chunk->cacheReadInProgress.load())
                continue;
            candidates.push_back(key);
            if (static_cast<int>(candidates.size()) >= available) break;
        }
    });

    if (!m_saveStore) {
        m_chunks.withUnique([&](ChunkStore& store) {
            for (const auto& key : candidates) {
                Chunk* chunk = store.findUnlocked(key.first, key.second);
                if (chunk == nullptr) continue;
                chunk->cacheChecked = true;
                chunk->lifecycle = Chunk::LifecycleState::Requested;
            }
        });
        return;
    }

    const auto storage = m_saveStore->workerSession();
    const uint32_t cacheVersion = m_generator.chunkCacheVersion();
    const auto fingerprint=Plugins::generationFingerprint(m_generator.generationConfig());
    const uint64_t epoch = m_streamEpoch;
    for (const auto& key : candidates) {
        bool claimed = false;
        m_chunks.withUnique([&](ChunkStore& store) {
            Chunk* chunk = store.findUnlocked(key.first, key.second);
            if (chunk == nullptr || chunk->generated.load() ||
                chunk->cacheChecked.load() || chunk->cacheReadInProgress.exchange(true))
                return;
            chunk->lifecycle = Chunk::LifecycleState::CacheReading;
            claimed = true;
        });
        if (!claimed) continue;
        ++m_cacheReadTasksInFlight;
        ChunkStreamer* streamer = this;
        m_cacheIo.enqueue([streamer, storage, key, epoch, cacheVersion,fingerprint] {
            Perf::Scope trace{"cache.read"};
            bool hit = false;
            std::vector<uint16_t> blocks;
            std::vector<BlockOverride> overrides;
            std::vector<PersistedBlockEntity> blockEntities;
            std::vector<SavedBlockTick> ticks;
            ChunkEntityLoadData population;
            std::vector<RegionGenerationData::PendingBlock> structures;
            try {
                ChunkLoadBundle bundle = storage->loadChunkLoadBundle(
                    key.first, key.second,
                    cacheVersion,fingerprint);
                if (bundle.generated) {
                    hit = true;
                    blocks = std::move(*bundle.generated);
                    structures=streamer->m_generator.pluginStructureBlocks(key.first*16,key.second*16);
                }
                overrides = std::move(bundle.overrides);
                blockEntities = std::move(bundle.blockEntities);
                ticks=std::move(bundle.ticks);
                population.entities = std::move(bundle.entities);
                population.populationVersion = bundle.entityPopulationVersion;
            } catch (...) {
                // loadGeneratedChunk handles disposable cache misses itself.
                // Never publish an empty durable partition on an I/O error.
                std::lock_guard lock(streamer->m_generationCompletionMutex);
                if (!streamer->m_generationError)
                    streamer->m_generationError = std::current_exception();
                --streamer->m_cacheReadTasksInFlight;
                return;
            }
            // Reuse the I/O lane's seed-keyed layout cache across adjacent
            // chunks, including base-cache hits. Only the main thread decides
            // whether spawning is enabled and merges with persisted entities.
            if (population.populationVersion == 0) {
                try {
                    Perf::Scope prepare{"population.prepare"};
                    population.villageSpawns = streamer->m_generator.villageSpawnsForChunk(
                        key.first, key.second);
                } catch (...) {
                    // Leave the optional unset for the synchronous fallback.
                }
            }
            {
                std::lock_guard lock(streamer->m_cacheCompletionMutex);
                streamer->m_cacheCompletions.push_back(
                    {key.first, key.second, epoch, hit, std::move(blocks),
                     std::move(overrides), std::move(blockEntities),std::move(ticks),
                     std::move(population), std::move(structures)});
            }
            --streamer->m_cacheReadTasksInFlight;
        });
    }
}

void ChunkStreamer::processCacheCompletions() {
    std::deque<CacheCompletion> completed;
    {
        std::lock_guard lock(m_cacheCompletionMutex);
        completed.swap(m_cacheCompletions);
    }
    if (completed.empty()) return;

    bool changed = false;
    m_chunks.withUnique([&](ChunkStore& store) {
        for (auto& result : completed) {
            Chunk* chunk = store.findUnlocked(result.cx, result.cz);
            if (chunk == nullptr || !chunk->cacheReadInProgress.load()) continue;
            m_world.installLoadedChunkDataUnlocked(
                result.cx, result.cz, result.overrides, result.blockEntities,result.ticks);
            m_prefetchedEntities[{result.cx, result.cz}] =
                std::move(result.population);
            chunk->cacheReadInProgress = false;
            chunk->cacheChecked = true;
            chunk->cacheHit = result.hit;
            if (result.hit) {
                chunk->loadRawBlocks(result.blocks);
                chunk->pluginStructures=std::move(result.pluginStructures);
                chunk->generated = true;
                chunk->generationInProgress = false;
                chunk->lifecycle = Chunk::LifecycleState::LocalLighting;
                queueGenerationCompletion(result.cx, result.cz);
                ++m_cacheHitCount;
                changed = true;
            } else {
                chunk->lifecycle = Chunk::LifecycleState::Requested;
                ++m_cacheMissCount;
            }
        }
    });
    if (changed) ++m_streamingRevision;
}

void ChunkStreamer::processCacheWriteCompletions() {
    std::deque<CacheWriteCompletion> completed;
    {
        std::lock_guard lock(m_cacheCompletionMutex);
        completed.swap(m_cacheWriteCompletions);
    }
    for (const auto& result : completed) {
        Chunk* chunk = nullptr;
        m_chunks.withUnique([&](ChunkStore& store) {
            chunk = store.findUnlocked(result.cx, result.cz);
            if (chunk == nullptr) return;
            chunk->baseCacheInProgress = false;
            if (result.success && !chunk->baseCacheDirty.load())
                chunk->clearBaseSnapshot();
            if (chunk->baseCacheDirty.load()) {
                chunk->baseCacheDirty = false;
                queueBaseCacheWriteUnlocked(chunk);
            }
        });
    }
    if (m_cacheWriteTasksInFlight.load() < Config::CHUNK_CACHE_WRITE_TASKS_IN_FLIGHT) {
        m_chunks.withUnique([&](ChunkStore& store) {
            store.forEachUniqueUnlocked([&](Chunk* chunk) {
                if (m_cacheWriteTasksInFlight.load() >=
                    Config::CHUNK_CACHE_WRITE_TASKS_IN_FLIGHT) return;
                if (chunk->baseCacheDirty.load() &&
                    !chunk->baseCacheInProgress.load()) {
                    chunk->baseCacheDirty = false;
                    queueBaseCacheWriteUnlocked(chunk);
                }
            });
        });
    }
}

void ChunkStreamer::queueBaseCacheWrite(Chunk* chunk) {
    if (chunk == nullptr) return;
    m_chunks.withUnique([&](ChunkStore&) { queueBaseCacheWriteUnlocked(chunk); });
}

void ChunkStreamer::queueBaseCacheWriteUnlocked(Chunk* chunk) {
    if (!m_saveStore || chunk == nullptr || !chunk->hasBaseSnapshot()) return;
    if (chunk->baseCacheInProgress.exchange(true)) {
        chunk->baseCacheDirty = true;
        return;
    }
    if (m_cacheWriteTasksInFlight.load() >= Config::CHUNK_CACHE_WRITE_TASKS_IN_FLIGHT) {
        chunk->baseCacheInProgress = false;
        chunk->baseCacheDirty = true;
        return;
    }
    const auto storage = m_saveStore->workerSession();
    const uint32_t cacheVersion = m_generator.chunkCacheVersion();
    const auto fingerprint=Plugins::generationFingerprint(m_generator.generationConfig());
    const int cx = chunk->cx;
    const int cz = chunk->cz;
    const uint64_t epoch = m_streamEpoch;
    const std::vector<uint16_t> blocks = chunk->baseSnapshot();
    ++m_cacheWriteTasksInFlight;
    ChunkStreamer* streamer = this;
    m_cacheIo.enqueue([streamer, storage, cx, cz, epoch, blocks, cacheVersion,fingerprint] {
        Perf::Scope trace{"cache.write"};
        bool success = false;
        try {
            storage->saveGeneratedChunk(cx, cz, blocks,
                                     cacheVersion,fingerprint);
            success = true;
        } catch (...) {
            // Cache writes are best effort; terrain remains deterministic.
        }
        {
            std::lock_guard lock(streamer->m_cacheCompletionMutex);
            streamer->m_cacheWriteCompletions.push_back(
                {cx, cz, epoch, success});
        }
        --streamer->m_cacheWriteTasksInFlight;
    });
}

void ChunkStreamer::enqueueGeneration(bool loading) {
    if (m_externalSnapshots) return;
    if (!m_threadPool) return;

    processCacheCompletions();
    processCacheWriteCompletions();
    enqueueCacheReads();

    const int boundedGenerationTasks = Config::chunkGenerationTasksInFlight(
        m_threadPool->threadCount(), loading);
    const int taskSlots = boundedGenerationTasks -
        m_generationTasksInFlight.load();
    if (taskSlots <= 0) return;

    std::vector<std::pair<int,int>> ungenerated;
    struct RegionTask {
        int originCX, originCZ;
        std::vector<Chunk*> chunks;  // row-major: [lcz * R + lcx]
    };
    std::vector<RegionTask> regions;
    std::unordered_set<uint64_t> available;
    std::unordered_set<uint64_t> visited;
    const int R = Config::REGION_SIZE_CHUNKS;  // 3
    const int PADDING = Config::REGION_PADDING;

    m_chunks.withShared([&](ChunkStore& store) {
        // Collect all ungenerated, not-in-progress chunk coords
        store.forEachUniqueUnlocked([&](Chunk* chunk) {
            if (chunk->cacheChecked.load() && !chunk->generated.load() &&
                !chunk->generationInProgress.load()) {
                ungenerated.push_back({chunk->cx, chunk->cz});
            }
        });
        if (ungenerated.empty()) return;
        std::sort(ungenerated.begin(), ungenerated.end(), [this](const auto& a, const auto& b) {
            const int da = priorityDistance(a.first, a.second);
            const int db = priorityDistance(b.first, b.second);
            return da != db ? da < db : a < b;
        });

        // Build a set for fast lookup
        for (auto& [cx, cz] : ungenerated) {
            available.insert(packedChunkKey(cx, cz));
        }

        // Greedy: try to form R×R regions from ungenerated chunks
        for (auto& [cx, cz] : ungenerated) {
            if (static_cast<int>(regions.size()) >= taskSlots) break;
            uint64_t key = packedChunkKey(cx, cz);
            if (visited.count(key)) continue;

            // Check if a full R×R region is available starting at (cx, cz)
            RegionTask region;
            region.originCX = cx;
            region.originCZ = cz;
            bool complete = true;

            for (int dcz = 0; dcz < R && complete; ++dcz) {
                for (int dcx = 0; dcx < R && complete; ++dcx) {
                    uint64_t nkey = packedChunkKey(cx + dcx, cz + dcz);
                    if (!available.count(nkey) || visited.count(nkey)) {
                        complete = false;
                        break;
                    }
                    // Get the chunk pointer
                    Chunk* chunk = store.findUnlocked(cx + dcx, cz + dcz);
                    if (chunk == nullptr) { complete = false; break; }
                    region.chunks.push_back(chunk);
                }
            }

            if (complete) {
                // Mark all chunks in region as visited and in-progress
                for (int dcz = 0; dcz < R; ++dcz) {
                    for (int dcx = 0; dcx < R; ++dcx) {
                        uint64_t nkey = packedChunkKey(cx + dcx, cz + dcz);
                        visited.insert(nkey);
                        store.findUnlocked(cx + dcx, cz + dcz)
                            ->generationInProgress = true;
                        store.findUnlocked(cx + dcx, cz + dcz)
                            ->lifecycle = Chunk::LifecycleState::Generating;
                    }
                }
                regions.push_back(std::move(region));
            }
        }
    });

    // Enqueue region tasks
    for (auto& reg : regions) {
        ChunkStreamer* streamerPtr = this;
        WorldGenerator* genPtr = &m_generator;
        int regionDistance2 = std::numeric_limits<int>::max();
        for (const Chunk* chunk : reg.chunks) {
            regionDistance2 = std::min(regionDistance2, priorityDistance(chunk->cx, chunk->cz));
        }

        ++m_generationTasksInFlight;
        m_threadPool->enqueuePriority([streamerPtr, genPtr, reg = std::move(reg), R, PADDING]() {
            Perf::Scope trace{"terrain.region"};
            struct Completion {
                std::atomic<int>& count;
                ~Completion() { --count; }
            } completion{streamerPtr->m_generationTasksInFlight};
            // Clone chunk pointers (non-const because we need to mutate)
            auto chunks = reg.chunks;

            std::vector<RegionGenerationData::PendingBlock> pendingOut;
            try {
                genPtr->generateRegion(reg.originCX, reg.originCZ, R, PADDING,
                                       chunks, pendingOut);
            } catch (...) {
                std::lock_guard lock(streamerPtr->m_generationCompletionMutex);
                if(!streamerPtr->m_generationError)streamerPtr->m_generationError=std::current_exception();
                return;
            }

            // Store pending blocks under the chunk mutex
            streamerPtr->m_chunks.withUnique([&](ChunkStore&) {
                for (auto& pb : pendingOut) {
                    int tcx = worldToChunk(static_cast<double>(pb.worldX), Config::CHUNK_SIZE_X);
                    int tcz = worldToChunk(static_cast<double>(pb.worldZ), Config::CHUNK_SIZE_Z);
                    streamerPtr->m_pendingBlocks[{tcx, tcz}].push_back(pb);
                }
            });
            for (const Chunk* chunk : reg.chunks) {
                if (chunk != nullptr)
                    streamerPtr->queueGenerationCompletion(chunk->cx, chunk->cz);
            }
            // A region can finish after one of its cross-region leaves' target
            // chunks was already published.  Requeue those targets so the
            // completion consumer applies the decoration without scanning all
            // resident chunks every frame.
            std::unordered_set<uint64_t> pendingTargets;
            for (const auto& pb : pendingOut) {
                const int tcx = worldToChunk(static_cast<double>(pb.worldX), Config::CHUNK_SIZE_X);
                const int tcz = worldToChunk(static_cast<double>(pb.worldZ), Config::CHUNK_SIZE_Z);
                pendingTargets.insert(streamerPtr->packedChunkKey(tcx, tcz));
            }
            for (const uint64_t packed : pendingTargets) {
                const int tcx = static_cast<int>(static_cast<int32_t>(packed >> 32));
                const int tcz = static_cast<int>(static_cast<int32_t>(packed & 0xffffffffu));
                streamerPtr->queueGenerationCompletion(tcx, tcz);
            }
        }, 1000000 - regionDistance2);
    }

    // Remaining ungenerated chunks (not part of any region) — legacy singleton path
    int scheduledTasks = static_cast<int>(regions.size());
    m_chunks.withShared([&](ChunkStore& store) {
        for (auto& [cx, cz] : ungenerated) {
            if (scheduledTasks >= taskSlots) break;
            uint64_t key = packedChunkKey(cx, cz);
            if (visited.count(key)) continue;

            Chunk* chunkPtr = store.findUnlocked(cx, cz);
            if (chunkPtr == nullptr) continue;
            if (chunkPtr->generated.load() || chunkPtr->generationInProgress.load()) continue;

            chunkPtr->generationInProgress = true;
            chunkPtr->lifecycle = Chunk::LifecycleState::Generating;
            visited.insert(key);

            WorldGenerator* genPtr = &m_generator;

            // Legacy neighborQuery for singleton chunks
            auto neighborQuery = [this, genPtr](int wx, int wz) -> std::optional<HeightBiome> {
                int ncx = worldToChunk(static_cast<double>(wx), Config::CHUNK_SIZE_X);
                int ncz = worldToChunk(static_cast<double>(wz), Config::CHUNK_SIZE_Z);
                bool available = false;
                m_chunks.withShared([&](ChunkStore& store) {
                    const Chunk* neighbor = store.findUnlocked(ncx, ncz);
                    available = neighbor != nullptr && neighbor->generated.load();
                });
                if (!available) return std::nullopt;
                return genPtr->queryHeightBiome(wx, wz);
            };

            auto blockSetter = [this](int wx, int wy, int wz, BlockId id) {
                if (!Config::isValidWorldY(wy)) return;
                int bsx = worldToChunk(static_cast<double>(wx), Config::CHUNK_SIZE_X);
                int bsz = worldToChunk(static_cast<double>(wz), Config::CHUNK_SIZE_Z);
                // A generator may finish after its target was published.
                // Only the completion consumer can modify a resident chunk.
                m_chunks.withUnique([&](ChunkStore&) {
                    m_pendingBlocks[{bsx,bsz}].push_back({wx,wy,wz,id});
                });
                queueGenerationCompletion(bsx,bsz);
            };

            // Structure blocks overwrite whatever the target chunk holds.
            // They always travel through the pending channel so application
            // stays order-independent across neighbor regions and can also
            // register Chest/Furnace block entities for world-generated work
            // blocks. queueGenerationCompletion makes the target chunk's
            // completion consumer apply (and register) them promptly.
            auto structureSetter = [this](int wx, int wy, int wz, BlockId id,
                                           StructureLootProfile lootProfile,
                                           uint64_t lootSeed) {
                if (!Config::isValidWorldY(wy)) return;
                int bsx = worldToChunk(static_cast<double>(wx), Config::CHUNK_SIZE_X);
                int bsz = worldToChunk(static_cast<double>(wz), Config::CHUNK_SIZE_Z);
                const bool needsEntity =
                    id == BlockId::CHEST || id == BlockId::FURNACE;
                m_chunks.withUnique([&](ChunkStore&) {
                    m_pendingBlocks[{bsx, bsz}].push_back(
                        {wx, wy, wz, id, true, needsEntity,
                         id == BlockId::CHEST ? lootProfile
                                              : StructureLootProfile::None,
                         lootSeed});
                });
                queueGenerationCompletion(bsx, bsz);
            };

            ChunkStreamer* streamerPtr = this;
            ++m_generationTasksInFlight;
            ++scheduledTasks;
            const int distance2 = priorityDistance(cx, cz);
            m_threadPool->enqueuePriority([streamerPtr, chunkPtr, genPtr, neighborQuery, blockSetter, structureSetter]() {
                Perf::Scope trace{"terrain.chunk"};
                struct Completion {
                    std::atomic<int>& count;
                    ~Completion() { --count; }
                } completion{streamerPtr->m_generationTasksInFlight};
                try {
                    genPtr->generate(*chunkPtr, neighborQuery, blockSetter,structureSetter);
                } catch (...) {
                    std::lock_guard lock(streamerPtr->m_generationCompletionMutex);
                    if(!streamerPtr->m_generationError)streamerPtr->m_generationError=std::current_exception();
                    return;
                }
                chunkPtr->generated = true;
                chunkPtr->generationInProgress = false;
                streamerPtr->queueGenerationCompletion(chunkPtr->cx, chunkPtr->cz);
            }, 1000000 - distance2);
        }
    });
}

void ChunkStreamer::processCompletedGenerations(bool rebuildLightingNow,
                                                double mainThreadBudgetMs) {
    processCacheCompletions();
    processCacheWriteCompletions();
    // Apply pending tree leaves for chunks that have finished generating
    std::vector<glm::ivec3> fluidSeeds;
    std::deque<std::pair<int, int>> completed;
    {
        std::lock_guard lock(m_generationCompletionMutex);
        if(m_generationError)std::rethrow_exception(m_generationError);
        completed.swap(m_generationCompletions);
    }
    std::unordered_set<uint64_t> completedKeys;
    std::vector<std::pair<int, int>> uniqueCompleted;
    uniqueCompleted.reserve(completed.size());
    for (const auto& key : completed) {
        if (completedKeys.insert(packedChunkKey(key.first, key.second)).second)
            uniqueCompleted.push_back(key);
    }
    std::sort(uniqueCompleted.begin(),uniqueCompleted.end());
    bool generationStateChanged = false;
    bool budgetExhausted = false;
    RuntimeClock budgetClock;
    const auto budgetStart = budgetClock.now();
    const double effectiveBudgetMs = rebuildLightingNow ? mainThreadBudgetMs : 0.0;
    size_t processedCount = 0;
    m_chunks.withUnique([&](ChunkStore& store) {
        // Persisted edits are always fluid wake-up sources at chunk load time.
        // AIR edits are retained because they can expose a natural fluid
        // across the newly available seam.
        auto collectFluidSeeds = [&](int cx, int cz, int edgeX, int edgeZ) {
            const Chunk* source = store.findUnlocked(cx, cz);
            if (source == nullptr || !source->generated.load()) return;
            m_world.forEachOverrideInChunkUnlocked(
                cx, cz, [&](uint32_t index, BlockId block) {
                    int x = 0, z = 0, y = 0;
                    decodeChunkIndex(index, x, z, y);
                    if (edgeX >= 0 && x != edgeX) return;
                    if (edgeZ >= 0 && z != edgeZ) return;
                    // Ordinary solid edits do not create a new flow source.
                    if (!isFluid(block) && block != BlockId::AIR) return;
                    fluidSeeds.push_back({
                        cx * Config::CHUNK_SIZE_X + x, y,
                        cz * Config::CHUNK_SIZE_Z + z});
                });
        };
        // Generated fluids are terrain, but their exposed surface cells must
        // still wake when a chunk is first attached.  Looking only at the
        // highest non-air cell of each column avoids the old 384-level seam
        // scan and avoids scheduling every submerged ocean cell.  Interior
        // cells are queued only when a local neighbor can receive a flow;
        // every edge fluid is queued so a later neighbor can continue a
        // waterfall across the seam.
        auto collectGeneratedFluidSeeds = [&](int cx, int cz,
                                               int edgeX, int edgeZ) {
            const Chunk* source = store.findUnlocked(cx, cz);
            if (source == nullptr || !source->generated.load()) return;
            const bool edgeScan = edgeX >= 0 || edgeZ >= 0;
            for (int z = 0; z < Config::CHUNK_SIZE_Z; ++z) {
                if (edgeZ >= 0 && z != edgeZ) continue;
                for (int x = 0; x < Config::CHUNK_SIZE_X; ++x) {
                    if (edgeX >= 0 && x != edgeX) continue;
                    const int y = source->getColumnMaxY(x, z);
                    if (!Config::isValidWorldY(y)) continue;
                    const BlockId block = source->getBlock(x, y, z);
                    const auto state = decodeFluidState(block);
                    if (!state.has_value()) continue;

                    bool wake = edgeScan || x == 0 ||
                        x == Config::CHUNK_SIZE_X - 1 || z == 0 ||
                        z == Config::CHUNK_SIZE_Z - 1;
                    const uint8_t amount = state->falling
                        ? static_cast<uint8_t>(8) : state->amount;
                    if (!wake) {
                        for (const glm::ivec3& offset :
                             FLUID_HORIZONTAL_OFFSETS) {
                            const int nx = x + offset.x;
                            const int nz = z + offset.z;
                            if (nx < 0 || nx >= Config::CHUNK_SIZE_X ||
                                nz < 0 || nz >= Config::CHUNK_SIZE_Z)
                                continue;
                            if (fluidCanReceiveAmount(
                                    source->getBlock(nx, y, nz),
                                    state->lava, amount, state->falling)) {
                                wake = true;
                                break;
                            }
                        }
                    }
                    if (!wake && y > Config::WORLD_MIN_Y &&
                        fluidCanReceiveAmount(
                            source->getBlock(x, y - 1, z), state->lava, 8,
                            true)) {
                        wake = true;
                    }
                    if (wake) {
                        fluidSeeds.push_back({
                            cx * Config::CHUNK_SIZE_X + x, y,
                            cz * Config::CHUNK_SIZE_Z + z});
                    }
                }
            }
        };
        for (; processedCount < uniqueCompleted.size(); ++processedCount) {
            if (effectiveBudgetMs > 0.0 &&
                RuntimeClock::seconds(RuntimeClock::elapsed(
                    budgetStart, budgetClock.now())) * 1000.0 >= effectiveBudgetMs) {
                budgetExhausted = true;
                break;
            }
            const auto& key = uniqueCompleted[processedCount];
            Chunk* chunk = store.findUnlocked(key.first, key.second);
            if (chunk == nullptr) continue;
            if (!chunk->generated.load()) continue;
            const bool firstApply =
                !m_world.overridesAppliedUnlocked(key.first, key.second);
            if(firstApply) {
                const auto& structures=chunk->pluginStructures;
                auto& pending=m_pendingBlocks[key];pending.insert(pending.end(),structures.begin(),structures.end());
            }
            const bool pendingChanged = applyPendingBlocksUnlocked(
                key.first, key.second, store);
            if (!firstApply && !pendingChanged) continue;
            if (firstApply)
                chunk->captureBaseSnapshot();
            if (chunk->hasBaseSnapshot())
                queueBaseCacheWriteUnlocked(chunk);
            if (firstApply) {
                m_world.applySavedChunkDataUnlocked(key.first, key.second);
            }
            m_world.scheduleLoadedTorchesUnlocked(*chunk);
            if (firstApply) {
                generationStateChanged = true;
                m_world.markStreamingLightDirty();
                // Existing meshes may have sampled this not-yet-generated
                // chunk as air with zero light.  Invalidate the complete
                // one-voxel dependency footprint, including diagonals used by
                // corner AO and smooth lighting.
                for (const auto& offset :
                     ChunkMesh::NEIGHBOR_DEPENDENCY_OFFSETS) {
                    Chunk* neighbor = store.findUnlocked(
                        key.first + offset[0], key.second + offset[1]);
                    if (neighbor != nullptr && neighbor->generated.load()) {
                        neighbor->markDirty();
                    }
                }
                // Wake every persisted edit in the newly generated chunk,
                // plus only the facing edge edits in its already-generated
                // neighbors.  An AIR edit is intentionally included: it can
                // expose a natural fluid on the other side of the seam.
                collectFluidSeeds(key.first, key.second, -1, -1);
                collectFluidSeeds(key.first - 1, key.second,
                                  Config::CHUNK_SIZE_X - 1, -1);
                collectFluidSeeds(key.first + 1, key.second, 0, -1);
                collectFluidSeeds(key.first, key.second - 1,
                                  -1, Config::CHUNK_SIZE_Z - 1);
                collectFluidSeeds(key.first, key.second + 1, -1, 0);

                // Re-activate exposed natural surface fluids without
                // inspecting every block in the 384-high boundary strips.
                collectGeneratedFluidSeeds(key.first, key.second, -1, -1);
                collectGeneratedFluidSeeds(key.first - 1, key.second,
                                           Config::CHUNK_SIZE_X - 1, -1);
                collectGeneratedFluidSeeds(key.first + 1, key.second, 0, -1);
                collectGeneratedFluidSeeds(key.first, key.second - 1,
                                           -1, Config::CHUNK_SIZE_Z - 1);
                collectGeneratedFluidSeeds(key.first, key.second + 1, -1, 0);
            } else if (pendingChanged) {
                generationStateChanged = true;
                m_world.markStreamingLightDirty();
                for (const auto& offset :
                     ChunkMesh::NEIGHBOR_DEPENDENCY_OFFSETS) {
                    Chunk* neighbor = store.findUnlocked(
                        key.first + offset[0], key.second + offset[1]);
                    if (neighbor != nullptr && neighbor->generated.load())
                        neighbor->markDirty();
                }
            }
            chunk->lifecycle = Chunk::LifecycleState::BoundaryLighting;
            m_boundaryLightingChunks.insert(
                packedChunkKey(key.first, key.second));
        }
    });
    // A loading-budget cutoff must not discard the untouched completion
    // tail. Those chunks still need saved edits, lighting initialization and
    // the lifecycle handoff before they can ever become mesh candidates.
    if (budgetExhausted) {
        std::lock_guard lock(m_generationCompletionMutex);
        for (size_t i = processedCount; i < uniqueCompleted.size(); ++i)
            m_generationCompletions.push_back(uniqueCompleted[i]);
    }
    if (generationStateChanged) ++m_streamingRevision;
    std::sort(fluidSeeds.begin(),fluidSeeds.end(),[](const auto& a,const auto& b) {
        return std::tie(a.x,a.y,a.z)<std::tie(b.x,b.y,b.z);
    });
    fluidSeeds.erase(std::unique(fluidSeeds.begin(),fluidSeeds.end()),fluidSeeds.end());
    for (const glm::ivec3& position : fluidSeeds)
        m_world.scheduleStreamingFluid(position);
    if (rebuildLightingNow && !budgetExhausted) {
        {
            Perf::Scope trace{"stream.lighting"};
            m_world.rebuildStreamingLightingIfDirty();
        }
        m_chunks.withUnique([&](ChunkStore& store) {
            for (const uint64_t packed : m_boundaryLightingChunks) {
                const int cx = static_cast<int>(static_cast<int32_t>(packed >> 32));
                const int cz = static_cast<int>(static_cast<int32_t>(packed & 0xffffffffu));
                Chunk* chunk = store.findUnlocked(cx, cz);
                if (chunk != nullptr && chunk->generated.load() &&
                    chunk->lightingInitialized.load() &&
                    chunk->lifecycle.load() != Chunk::LifecycleState::Renderable)
                    chunk->lifecycle = Chunk::LifecycleState::WaitingForMesh;
            }
        });
        m_boundaryLightingChunks.clear();
    }
}

StreamingProgress ChunkStreamer::generationProgress() const {
    StreamingProgress progress;
    m_chunks.withShared([&](ChunkStore& store) {
        progress.total = m_visibleChunkCount;
        for (const auto& key : m_desiredChunks) {
            if (!m_visibleChunkSet.count(packedChunkKey(key.first, key.second))) continue;
            const Chunk* chunk = store.findUnlocked(key.first, key.second);
            // Progress reports worker output. Activation also needs the
            // main-thread handoff, checked separately via World::chunkState.
            if (chunk != nullptr && chunk->generated.load()) {
                ++progress.completed;
                if (chunk->cacheHit.load()) ++progress.cacheHits;
                if (!chunk->cacheHit.load() && chunk->cacheChecked.load())
                    ++progress.cacheMisses;
                if (chunk->lightingInitialized.load()) ++progress.lightingReady;
                if (chunk->meshReady.load()) ++progress.meshReady;
                if (chunk->lifecycle.load() == Chunk::LifecycleState::Renderable)
                    ++progress.renderable;
            }
        }
    });
    return progress;
}

StreamingProgress ChunkStreamer::loadingProgress() const {
    StreamingProgress progress;
    m_chunks.withShared([&](ChunkStore& store) {
        progress.total = m_visibleChunkCount;
        for (const auto& key : m_desiredChunks) {
            if (!m_visibleChunkSet.count(packedChunkKey(key.first, key.second))) continue;
            const Chunk* chunk = store.findUnlocked(key.first, key.second);
            if (chunk == nullptr) continue;
            if (chunk->generated.load()) {
                if (chunk->cacheHit.load()) ++progress.cacheHits;
                if (!chunk->cacheHit.load() && chunk->cacheChecked.load())
                    ++progress.cacheMisses;
                if (chunk->lightingInitialized.load()) ++progress.lightingReady;
                if (chunk->meshReady.load()) ++progress.meshReady;
                if (chunk->lifecycle.load() == Chunk::LifecycleState::Renderable)
                    ++progress.renderable;
            }
            if (chunk->generated.load() && !chunk->isDirty() &&
                !chunk->meshInProgress.load() && !chunk->meshReady.load()) {
                ++progress.completed;
            }
        }
    });
    return progress;
}

void ChunkStreamer::persistGeneratedChunks() {
    if (!m_saveStore) return;
    m_chunks.withUnique([this](ChunkStore& store) {
        store.forEachUniqueUnlocked([this](Chunk* chunk) {
            if (!chunk->generated.load() || chunk->cacheHit.load()) return;
            if (!chunk->hasBaseSnapshot()) chunk->captureBaseSnapshot();
            if (!chunk->baseCacheInProgress.load()) {
                chunk->baseCacheDirty = false;
                queueBaseCacheWriteUnlocked(chunk);
            }
        });
    });
    drainCacheWrites();
}

std::optional<ChunkEntityLoadData>
ChunkStreamer::takePrefetchedChunkEntities(int cx, int cz) {
    const auto it = m_prefetchedEntities.find({cx, cz});
    if (it == m_prefetchedEntities.end()) return std::nullopt;
    auto result = std::move(it->second);
    m_prefetchedEntities.erase(it);
    return result;
}

void ChunkStreamer::waitForInitialGeneration(int maxWaitMs) {
    RuntimeClock clock; const auto start = clock.now();

    while (true) {
        // Check if all chunks are generated
        bool allGenerated = true;
        m_chunks.withShared([&](ChunkStore& store) {
            store.forEachSharedUnlocked([&](const Chunk* chunk) {
                if (chunk->cacheReadInProgress.load()) {
                    allGenerated = false;
                    return;
                }
                if (!chunk->generated.load() && !chunk->generationInProgress.load()) {
                    // Not generated and not being worked on — shouldn't happen
                    // if enqueue was called, but handle gracefully
                    allGenerated = false;
                    return;
                }
                if (chunk->generationInProgress.load()) {
                    allGenerated = false;
                    return;
                }
            });
        });

        if (allGenerated) break;

        const auto elapsed = RuntimeClock::milliseconds(
            RuntimeClock::elapsed(start, clock.now()));
        if (elapsed >= static_cast<uint64_t>(std::max(0, maxWaitMs))) break;

        // A small thread pool may deliberately keep one worker available for
        // the main thread. Feed the bounded generation window while waiting
        // so a target larger than that window is not left unscheduled.
        enqueueGeneration();

        // Yield to let worker threads run
        std::this_thread::sleep_for(std::chrono::microseconds(500));
    }
}

bool ChunkStreamer::applyPendingBlocksUnlocked(int cx, int cz,
                                               ChunkStore& store) {
    auto it = m_pendingBlocks.find({cx, cz});
    if (it == m_pendingBlocks.end()) return false;

    Chunk* chunk = store.findUnlocked(cx, cz);
    if (chunk == nullptr || !chunk->generated.load()) return false;
    std::vector<BlockEdit> writes;
    writes.reserve(it->second.size());
    std::vector<const RegionGenerationData::PendingBlock*> entities;
    std::map<uint32_t,BlockId> staged;
    std::set<uint32_t> decorated;
    // Delayed cross-region decorations must never overwrite a player edit
    // or revive a generated container that was removed after first publish.
    std::set<uint32_t> overrides;
    if(m_world.overridesAppliedUnlocked(cx,cz))
        m_world.forEachOverrideInChunkUnlocked(cx,cz,[&](uint32_t index,BlockId){overrides.insert(index);});
    for(const auto& b:m_generator.pluginModifierBlocks(chunk->worldX(),chunk->worldZ(),16,16,false))
        decorated.insert(static_cast<uint32_t>(b.x-chunk->worldX()+(b.z-chunk->worldZ())*16+Config::worldYToStorageY(b.y)*256));
    for(const auto& b:chunk->pluginStructures)decorated.insert(static_cast<uint32_t>(b.worldX-chunk->worldX()+(b.worldZ-chunk->worldZ())*16+Config::worldYToStorageY(b.worldY)*256));
    // Two passes make application order-independent: ordinary leaf
    // decorations first, then overwrite structure blocks unconditionally.
    // A structure can therefore clear AIR or cover leaves regardless of
    // which neighbor region finished generation first. Structure Chest and
    // Furnace blocks additionally register their runtime block entity here.
    for (int pass = 0; pass < 2; ++pass) {
        for (auto& pb : it->second) {
            if ((pass == 0) == pb.overwrite) continue;
            int lx = pb.worldX - chunk->worldX();
            int lz = pb.worldZ - chunk->worldZ();
            if (lx < 0 || lx >= 16 || lz < 0 || lz >= 16 ||
                !Config::isValidWorldY(pb.worldY))
                continue;
            // Final plugin decorations own these voxels, including AIR. Delayed
            // builtin structures must not change them or create stale containers.
            if(pb.structureKey.empty()&&decorated.count(static_cast<uint32_t>(lx+lz*16+Config::worldYToStorageY(pb.worldY)*256)))continue;
            const auto index=static_cast<uint32_t>(lx+lz*16+Config::worldYToStorageY(pb.worldY)*256);
            if(overrides.contains(index))continue;
            if(!pb.overwrite) {
                const auto previous=staged.find(index);
                const auto cur=previous!=staged.end()?previous->second:chunk->getBlock(lx,pb.worldY,lz);
                const bool leaf=cur==BlockId::LEAVES || cur==BlockId::BIRCH_LEAVES ||
                    cur==BlockId::SPRUCE_LEAVES || cur==BlockId::JUNGLE_LEAVES || cur==BlockId::ACACIA_LEAVES;
                if(cur!=BlockId::AIR && !leaf && cur!=BlockId::SNOW)continue;
            }
            staged[index]=pb.id;
            writes.push_back({{lx,pb.worldY,lz},pb.id});
            if(pb.needsBlockEntity)entities.push_back(&pb);
        }
    }
    const bool changed=chunk->installBlockBatch(BlockEditMode::Generation,writes);
    for(const auto* pb:entities) {
        const auto index=static_cast<uint32_t>(pb->worldX-chunk->worldX()+
            (pb->worldZ-chunk->worldZ())*16+Config::worldYToStorageY(pb->worldY)*256);
        if(staged.at(index)==pb->id)
            m_world.registerGeneratedBlockEntityUnlocked(cx,cz,index,pb->id,pb->lootProfile,pb->lootSeed,pb);
    }
    m_pendingBlocks.erase(it);
    return changed;
}
