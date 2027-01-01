#include "world/LodInternal.h"
#include "plugins/ContentQueries.h"

#include "Config.h"
#include "core/Platform.h"
#include "debug/Log.h"
#include "world/WorldStorage.h"
#include "world/MeshDevice.h"
#include "threading/ThreadPool.h"
#include "world/Chunk.h"
#include "world/SurfaceClimate.h"
#include "world/WorldGenerator.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <limits>
#include <system_error>
#include <type_traits>
#include <glm/gtc/matrix_transform.hpp>

using namespace LodDetail;

void LodTerrainSystem::observeExactChunks(const std::vector<Chunk*>& activeChunks) {
    if (!m_threadPool || !m_generator || m_cacheRoot.empty()) return;
    const LodWorkBudget budget = lodWorkBudget(m_settings.aggressiveness);
    if (m_requests.tasksInFlight.load() >= budget.maxInFlight) return;
    for (Chunk* chunk : activeChunks) {
        if (!chunk || !chunk->generated.load()) continue;
        const uint64_t packed = packedChunkKey(chunk->cx, chunk->cz);
        const uint64_t revision = chunk->dataRevision();
        const auto found = m_exactRevisions.find(packed);
        if (found != m_exactRevisions.end() && found->second == revision) continue;
        std::vector<uint16_t> blocks;
        std::vector<uint8_t> light;
        chunk->copyRawState(blocks, light);
        m_exactRevisions[packed] = revision;
        const int cx = chunk->cx, cz = chunk->cz;
        WorldGenerator* generator = m_generator;
        const auto root = m_cacheRoot;
        ++m_requests.tasksInFlight;
        auto task = [this, blocks = std::move(blocks), cx, cz,
                     revision, generator, root]() mutable {
            struct CompletionGuard {
                std::atomic<int>& count;
                ~CompletionGuard() { --count; }
            } guard{m_requests.tasksInFlight};
            try {
                LodTileData data = extractExactLodChunk(blocks);
                const bool persisted = writeTileFile(
                    exactPath(root, cx, cz), {cx, cz, 0}, *generator, data,true);
                std::lock_guard lock(m_requests.completionMutex);
                m_requests.exactCompletions.push_back(
                    {cx, cz, revision, persisted});
            } catch (...) {
                std::lock_guard lock(m_requests.completionMutex);
                m_requests.exactCompletions.push_back({cx, cz, revision, false});
                throw;
            }
        };
        try {
            m_requests.tasks.submit(*m_threadPool, std::move(task), 1000);
        } catch (...) {
            --m_requests.tasksInFlight;
            m_exactRevisions.erase(packed);
            throw;
        }
        break;
    }
}

void LodTerrainSystem::enqueueRequests(bool allowRefinements) {
    if (!m_threadPool || !m_generator || m_cacheRoot.empty()) return;
    const LodWorkBudget budget = lodWorkBudget(m_settings.aggressiveness);
    auto enqueuePass = [&](bool replacements) {
        constexpr uint8_t levelCount = 13;
        while (m_requests.tasksInFlight.load() < budget.maxInFlight) {
            bool enqueued = false;
            for (uint8_t offset = 0; offset < levelCount && !enqueued; ++offset) {
                const uint8_t level = static_cast<uint8_t>(
                    (m_requests.nextRequestLevel + offset) % levelCount);
                for (const Request& request : m_desired) {
                    if (request.key.level != level) continue;
                    auto found = m_tiles.find(request.key);
                    if (found != m_tiles.end()) {
                        found->second->minimumDistance = request.minimumDistance;
                        found->second->maximumDistance = request.maximumDistance;
                        found->second->distance2 = request.distance2;
                        if (found->second->queued || found->second->pendingMesh ||
                            (!found->second->dirty && found->second->resident))
                            continue;
                        // A valid empty tile is coverage too. Loading must not
                        // rebuild it merely because it has no GPU geometry.
                        if (!allowRefinements && found->second->resident &&
                            (found->second->mesh.gpuReady ||
                             found->second->mesh.indexCount == 0))
                            continue;
                    }
                    const bool hasRenderableMesh = found != m_tiles.end() &&
                        (found->second->mesh.gpuReady ||
                         !found->second->mesh.empty());
                    if (hasRenderableMesh != replacements) continue;
                    if (found == m_tiles.end()) {
                        auto tile = std::make_unique<Tile>();
                        tile->key = request.key;
                        found = m_tiles.emplace(request.key, std::move(tile)).first;
                    }
                    found->second->queued = true;
                    found->second->dirty = false;
                    found->second->minimumDistance = request.minimumDistance;
                    found->second->maximumDistance = request.maximumDistance;
                    found->second->distance2 = request.distance2;
                    const uint64_t epoch = m_requests.epoch;
                    const uint64_t sourceRevision = found->second->sourceRevision;
                    std::optional<LodTileData> replicaColumns;
                    const auto correction = m_replicaColumns.find(request.key);
                    if (correction != m_replicaColumns.end()) replicaColumns = correction->second.data;
                    const int spanLimit = lodVerticalSpanLimit(m_settings.precision);
                    WorldGenerator* generator = m_generator;
                    const auto root = m_cacheRoot;
                    const auto exact = exactChunksForTile(request.key);
                    const LodTileKey key = request.key;
                    ++m_requests.tasksInFlight;
                    auto task = [this, key, epoch, spanLimit, generator,
                                 root, exact, sourceRevision, replicaColumns = std::move(replicaColumns)]() {
                        struct CompletionGuard {
                            std::atomic<int>& count;
                            ~CompletionGuard() { --count; }
                        } guard{m_requests.tasksInFlight};
                        try {
                            LodTileData data;
                            std::optional<LodTileData> generatedTile;
                            if (!readTileFile(tilePath(root, key), key,
                                              *generator, data)) {
                                data = buildApproximateLodTile(*generator, key);
                                generatedTile=data;
                            }
                            // Older r4 approximate tiles stored only a short
                            // surface slab. Repair them in memory as well so
                            // existing worlds get continuous coverage.
                            if (!generator->isNether()&&!generator->customGenerator()&&
                                generator->generationConfig().modifiers.empty()) {
                                for (LodColumn& column : data.columns) {
                                    if (!column.exact && !column.spans.empty())
                                        column.spans.front().bottom =
                                            Config::WORLD_MIN_Y;
                                }
                            }
                            overlayExactChunks(data, key, root, *generator, exact);
                            if (replicaColumns) for (size_t i = 0; i < data.columns.size(); ++i)
                                if (replicaColumns->columns[i].exact) data.columns[i] = replicaColumns->columns[i];
                            LodExactNeighborTiles neighbors;
                            const LodExactNeighborTiles* neighborPointer = nullptr;
                            if (key.level == 0 && isFullyExact(data)) {
                                neighbors = readExactNeighbors(
                                    root, *generator, key.x, key.z);
                                neighborPointer = &neighbors;
                            }
                            LodNeighborEdges edges;
                            const LodNeighborEdges* edgePointer = nullptr;
                            if (key.level > 0 || !isFullyExact(data)) {
                                edges = sampleApproximateLodNeighborEdges(*generator, key);
                                edgePointer = &edges;
                            }
                            ChunkMesh mesh = buildLodTileMesh(
                                data, 1 << key.level, spanLimit, neighborPointer,
                                edgePointer, true, !generator->isNether(), generator->content());
                            applyLodClimate(mesh, *generator, key);
                            // A neighbor callback fault must not leave a newly
                            // written tile from an incomplete sampling request.
                            if(generatedTile)writeTileFile(tilePath(root,key),key,*generator,*generatedTile);
                            {
                                std::lock_guard lock(m_requests.completionMutex);
                                m_requests.completions.push_back({key, epoch,
                                    std::move(data), std::move(mesh), true, sourceRevision});
                            }
                        } catch (...) {
                            std::lock_guard lock(m_requests.completionMutex);
                            m_requests.completions.push_back({key, epoch, {}, {}, false, sourceRevision});
                            throw;
                        }
                    };
                    try {
                        m_requests.tasks.submit(*m_threadPool, std::move(task),
                            100 - static_cast<int>(
                                std::min(request.distance2, 1000000.0f)));
                    } catch (...) {
                        --m_requests.tasksInFlight;
                        found->second->queued = false;
                        found->second->dirty = true;
                        throw;
                    }
                    m_requests.nextRequestLevel = static_cast<uint8_t>(
                        (level + 1) % levelCount);
                    enqueued = true;
                    break;
                }
            }
            if (!enqueued) return;
        }
    };
    // Missing coverage is correctness-critical. Cycle across active levels so
    // dense fine rings cannot postpone all outer Heaven bands; requests within
    // each level retain their near-to-far ordering. Stale exact refinements
    // keep their old GPU mesh and must never starve a newly visible tile.
    enqueuePass(false);
    if (allowRefinements) enqueuePass(true);
}
