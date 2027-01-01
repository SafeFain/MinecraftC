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

void LodTerrainSystem::rebuildSelection() {
    m_desired.clear();
    if (!m_settings.enabled || !m_generator) return;
    m_desired = selectTiles(m_settings, m_centerChunkX, m_centerChunkZ,
                            m_nearDistanceChunks, m_nearFallbackChunks);
    std::unordered_set<LodTileKey, LodTileKeyHash> wanted;
    for (const Request& request : m_desired) wanted.insert(request.key);
    for (auto it = m_tiles.begin(); it != m_tiles.end();) {
        if (wanted.count(it->first) != 0) { ++it; continue; }
        if (it->second->mesh.gpuReady && m_renderer) {
            m_gpuBytes -= std::min(m_gpuBytes, it->second->gpuBytes);
            m_renderer->releaseChunkMesh(it->second->mesh);
            it->second->gpuBytes = 0;
        }
        size_t cpuBytes = it->second->data.memoryBytes() +
            it->second->mesh.uploadBytes();
        if (it->second->pendingData)
            cpuBytes += it->second->pendingData->memoryBytes() +
                it->second->pendingMesh->uploadBytes();
        m_cpuBytes -= std::min(m_cpuBytes, cpuBytes);
        it = m_tiles.erase(it);
    }
    for (auto it = m_replicaColumns.begin(); it != m_replicaColumns.end();) {
        if (wanted.count(it->first)) { ++it; continue; }
        m_replicaBytes -= it->second.data.memoryBytes();
        it = m_replicaColumns.erase(it);
    }
    m_selectionDirty = false;
}

void LodTerrainSystem::processCompleted(IChunkMeshDevice* renderer,
                                        bool allowRefinements) {
    if (renderer) m_renderer = renderer;
    const LodWorkBudget budget = lodWorkBudget(m_settings.aggressiveness);
    const auto deadline = std::chrono::steady_clock::now() +
        std::chrono::duration_cast<std::chrono::steady_clock::duration>(
            std::chrono::duration<double, std::milli>(budget.completionMs));
    int uploads = 0;
    size_t uploadBytes = 0;
    while (std::chrono::steady_clock::now() < deadline) {
        ExactCompletion exact;
        bool hasExact = false;
        Completion completion;
        bool hasCompletion = false;
        {
            std::lock_guard lock(m_requests.completionMutex);
            if (!m_requests.exactCompletions.empty()) {
                exact = std::move(m_requests.exactCompletions.front());
                m_requests.exactCompletions.pop_front();
                hasExact = true;
            } else if (!m_requests.completions.empty()) {
                completion = std::move(m_requests.completions.front());
                m_requests.completions.pop_front();
                hasCompletion = true;
            }
        }
        if (!hasExact && !hasCompletion) break;
        if (hasExact) {
            const uint64_t packed = packedChunkKey(exact.cx, exact.cz);
            const auto revision = m_exactRevisions.find(packed);
            if (revision == m_exactRevisions.end() ||
                revision->second != exact.revision) continue;
            if (!exact.persisted) {
                m_exactRevisions.erase(revision);
                continue;
            }
            // Selection epochs change on movement and settings edits, but an
            // exact chunk remains valid for the same generator and revision.
            m_exactColumnsByX[exact.cx].insert(exact.cz);
            invalidateTilesForChunk(exact.cx, exact.cz);
            continue;
        }
        auto found = m_tiles.find(completion.key);
        if (found == m_tiles.end()) continue;
        Tile& tile = *found->second;
        tile.queued = false;
        if (!completion.success) {
            tile.dirty = true;
            continue;
        }
        if (completion.epoch != m_requests.epoch || completion.sourceRevision != tile.sourceRevision) {
            tile.dirty = true;
            continue;
        }
        m_cpuBytes += completion.data.memoryBytes() + completion.mesh.uploadBytes();
        tile.resident = true;
        if (tile.mesh.gpuReady || !tile.mesh.empty()) {
            if (tile.pendingData) {
                m_cpuBytes -= std::min(m_cpuBytes,
                    tile.pendingData->memoryBytes() + tile.pendingMesh->uploadBytes());
            }
            tile.pendingData.emplace(std::move(completion.data));
            tile.pendingMesh.emplace(std::move(completion.mesh));
        } else {
            tile.data = std::move(completion.data);
            tile.mesh = std::move(completion.mesh);
        }
    }
    if (renderer) {
        for (const Request& request : m_desired) {
            if (uploads >= budget.uploadsPerFrame) break;
            const auto found = m_tiles.find(request.key);
            if (found == m_tiles.end()) continue;
            Tile& tile = *found->second;
            ChunkMesh* candidate = tile.pendingMesh
                ? &*tile.pendingMesh : &tile.mesh;
            if (candidate->empty() || (!tile.pendingMesh && candidate->gpuReady))
                continue;
            const size_t bytes = candidate->uploadBytes();
            if (uploads > 0 && uploadBytes + bytes > budget.uploadBytesPerFrame)
                continue;
            if (tile.pendingMesh) {
                const size_t oldCpuBytes = tile.data.memoryBytes() +
                    tile.mesh.uploadBytes();
                if (tile.mesh.gpuReady) renderer->releaseChunkMesh(tile.mesh);
                m_gpuBytes -= std::min(m_gpuBytes, tile.gpuBytes);
                renderer->uploadChunkMesh(*tile.pendingMesh);
                tile.data = std::move(*tile.pendingData);
                tile.mesh = std::move(*tile.pendingMesh);
                tile.pendingData.reset();
                tile.pendingMesh.reset();
                m_cpuBytes -= std::min(m_cpuBytes, oldCpuBytes);
            } else {
                renderer->uploadChunkMesh(tile.mesh);
            }
            tile.gpuBytes = bytes;
            m_gpuBytes += bytes;
            uploadBytes += bytes;
            ++uploads;
            tile.mesh.vertices.clear();
            tile.mesh.vertices.shrink_to_fit();
            tile.mesh.indices.clear();
            tile.mesh.indices.shrink_to_fit();
            m_cpuBytes -= std::min(m_cpuBytes, bytes);
        }
    }
    // Selection bounds resident memory. Evicting a selected, unfinished tile
    // here would immediately request it again and can prevent coverage forever.
    enqueueRequests(allowRefinements);
    rebuildSubmissions();
}

void LodTerrainSystem::rebuildSubmissions() {
    m_submissions.clear();
    const double originX = m_playerPosition.x;
    const double originZ = m_playerPosition.z;
    std::unordered_map<LodTileKey, const Request*, LodTileKeyHash> requests;
    requests.reserve(m_desired.size());
    for (const Request& request : m_desired)
        requests.emplace(request.key, &request);
    auto ready = [this](const LodTileKey& key) {
        const auto found = m_tiles.find(key);
        return found != m_tiles.end() && found->second->resident &&
            (found->second->mesh.gpuReady ||
             (found->second->mesh.indexCount == 0 &&
              !found->second->pendingMesh));
    };
    auto parentKey = [](const Request& request) {
        const int tileSize = LodTileData::SIDE << request.key.level;
        const int parentSize = static_cast<int>(request.maximumGrid);
        const int ratio = parentSize / tileSize;
        uint8_t level = request.key.level;
        for (int step = ratio; step > 1; step >>= 1) ++level;
        return LodTileKey{floorDiv(request.key.x, ratio),
                          floorDiv(request.key.z, ratio), level};
    };
    std::unordered_set<LodTileKey, LodTileKeyHash> missingFineParents;
    for (const Request& request : m_desired) {
        if (request.maximumGrid > 0.0f && !ready(request.key))
            missingFineParents.insert(parentKey(request));
    }
    for (const Request& request : m_desired) {
        const auto found = m_tiles.find(request.key);
        if (found == m_tiles.end() || !found->second->mesh.gpuReady) continue;
        float minimumDistance = request.minimumDistance;
        float maximumDistance = request.maximumDistance;
        if (missingFineParents.count(request.key) != 0)
            minimumDistance = 0.0f;
        if (request.maximumGrid > 0.0f) {
            const LodTileKey parent = parentKey(request);
            const auto parentRequest = requests.find(parent);
            if (parentRequest != requests.end() && !ready(parent))
                maximumDistance = parentRequest->second->maximumDistance;
        }
        const int cellSize = 1 << request.key.level;
        const int64_t worldX = static_cast<int64_t>(request.key.x) *
            LodTileData::SIDE * cellSize;
        const int64_t worldZ = static_cast<int64_t>(request.key.z) *
            LodTileData::SIDE * cellSize;
        const int tileSize = LodTileData::SIDE * cellSize;
        const int grid = static_cast<int>(std::max(
            request.minimumGrid, request.maximumGrid));
        const auto phase = [grid](int64_t coordinate) {
            return grid > 0 ? static_cast<float>(
                (coordinate % grid + grid) % grid) : 0.0f;
        };
        const glm::mat4 model = glm::translate(glm::mat4(1.0f), glm::vec3(
            static_cast<float>(static_cast<double>(worldX) - originX), 0.0f,
            static_cast<float>(static_cast<double>(worldZ) - originZ)));
        m_submissions.push_back({&found->second->mesh, model,
            glm::vec4(phase(worldX), request.minimumGrid,
                      phase(worldZ), request.maximumGrid),
            tileSize, minimumDistance, maximumDistance, request.distance2});
    }
}

void LodTerrainSystem::releaseGpuMeshes(bool retainCpuGeometry) {
    if (m_renderer) {
        for (auto& [key, tile] : m_tiles) {
            (void)key;
            if (tile->mesh.gpuReady) m_renderer->releaseChunkMesh(tile->mesh);
            tile->gpuBytes = 0;
        }
    } else {
        for (auto& [key, tile] : m_tiles) {
            (void)key;
            tile->mesh.abandonGpuResources();
            tile->gpuBytes = 0;
        }
    }
    m_gpuBytes = 0;
    m_submissions.clear();
    if (retainCpuGeometry) {
        m_cpuBytes = 0;
        const int spanLimit = lodVerticalSpanLimit(m_settings.precision);
        for (auto& [key, tile] : m_tiles) {
            if (tile->mesh.empty()) {
                LodExactNeighborTiles neighbors;
                const LodExactNeighborTiles* neighborPointer = nullptr;
                if (m_generator && key.level == 0 && isFullyExact(tile->data)) {
                    neighbors = readExactNeighbors(
                        m_cacheRoot, *m_generator, key.x, key.z);
                    neighborPointer = &neighbors;
                }
                LodNeighborEdges edges;
                const LodNeighborEdges* edgePointer = nullptr;
                if (m_generator && (key.level > 0 ||
                                    !isFullyExact(tile->data))) {
                    edges = sampleApproximateLodNeighborEdges(*m_generator, key);
                    edgePointer = &edges;
                }
                tile->mesh = buildLodTileMesh(tile->data, 1 << key.level,
                    spanLimit, neighborPointer, edgePointer, true,!m_generator||!m_generator->isNether(),
                    m_generator ? m_generator->content() : Plugins::content());
                if (m_generator) applyLodClimate(tile->mesh, *m_generator, key);
            }
            m_cpuBytes += tile->data.memoryBytes() + tile->mesh.uploadBytes();
            if (tile->pendingData && tile->pendingMesh)
                m_cpuBytes += tile->pendingData->memoryBytes() +
                    tile->pendingMesh->uploadBytes();
        }
    }
}
