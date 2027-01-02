#include "world/ChunkStreamer.h"

#include <stdexcept>
#include <set>
#include <tuple>

#include "world/WorldStorage.h"
#include "threading/ThreadPool.h"
#include "world/Chunk.h"
#include "world/ChunkCoordinates.h"
#include "world/ChunkStore.h"
#include "world/FluidLogic.h"
#include "world/WorldGenContext.h"
#include "world/WorldGenerator.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <thread>

void ChunkStreamer::drainCacheWrites() {
    // A single I/O lane may finish one write and schedule the next dirty
    // snapshot from processCacheWriteCompletions().  Drain until that chain is
    // exhausted instead of stopping after the first wave.
    for (;;) {
        m_cache.io.drain();
        processCacheWriteCompletions();
        bool pending = m_cache.writesInFlight.load() != 0;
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

void ChunkStreamer::enqueueCacheReads() {
    if (m_externalSnapshots) return;
    const int available = Config::CHUNK_CACHE_READ_TASKS_IN_FLIGHT -
        m_cache.readsInFlight.load();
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

    if (candidates.empty()) return;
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
        ++m_cache.readsInFlight;
        ChunkStreamer* streamer = this;
        m_cache.io.enqueue([streamer, storage, key, epoch, cacheVersion,fingerprint] {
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
                streamer->m_generation.fail();
                --streamer->m_cache.readsInFlight;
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
                std::lock_guard lock(streamer->m_cache.mutex);
                streamer->m_cache.reads.push_back(
                    {key.first, key.second, epoch, hit, std::move(blocks),
                     std::move(overrides), std::move(blockEntities),std::move(ticks),
                     std::move(population), std::move(structures)});
            }
            --streamer->m_cache.readsInFlight;
        });
    }
}

void ChunkStreamer::processCacheCompletions() {
    std::deque<CacheCompletion> completed;
    {
        std::lock_guard lock(m_cache.mutex);
        completed.swap(m_cache.reads);
    }
    if (completed.empty()) return;

    bool changed = false;
    m_chunks.withUnique([&](ChunkStore& store) {
        for (auto& result : completed) {
            Chunk* chunk = store.findUnlocked(result.cx, result.cz);
            if (chunk == nullptr || !chunk->cacheReadInProgress.load()) continue;
            m_world.installLoadedChunkDataUnlocked(
                result.cx, result.cz, result.overrides, result.blockEntities,result.ticks);
            m_cache.prefetched[{result.cx, result.cz}] =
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
                m_generation.push(result.cx, result.cz);
                ++m_cache.hits;
                changed = true;
            } else {
                chunk->lifecycle = Chunk::LifecycleState::Requested;
                ++m_cache.misses;
            }
        }
    });
    if (changed) ++m_streamingRevision;
}

void ChunkStreamer::processCacheWriteCompletions() {
    std::deque<CacheWriteCompletion> completed;
    {
        std::lock_guard lock(m_cache.mutex);
        completed.swap(m_cache.writes);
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
    if (m_cache.writesInFlight.load() < Config::CHUNK_CACHE_WRITE_TASKS_IN_FLIGHT) {
        m_chunks.withUnique([&](ChunkStore& store) {
            store.forEachUniqueUnlocked([&](Chunk* chunk) {
                if (m_cache.writesInFlight.load() >=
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
    if (m_cache.writesInFlight.load() >= Config::CHUNK_CACHE_WRITE_TASKS_IN_FLIGHT) {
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
    ++m_cache.writesInFlight;
    ChunkStreamer* streamer = this;
    m_cache.io.enqueue([streamer, storage, cx, cz, epoch, blocks, cacheVersion,fingerprint] {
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
            std::lock_guard lock(streamer->m_cache.mutex);
            streamer->m_cache.writes.push_back(
                {cx, cz, epoch, success});
        }
        --streamer->m_cache.writesInFlight;
    });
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

bool ChunkStreamer::takePrefetchedChunkEntities(int cx, int cz, ChunkEntityLoadData& out) {
    auto entry = m_cache.prefetched.extract({cx, cz});
    if (!entry) return false;
    out = std::move(entry.mapped());
    return true;
}
