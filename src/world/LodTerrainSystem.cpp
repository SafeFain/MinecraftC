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

uint64_t LodTerrainSystem::packedChunkKey(int cx, int cz) {
    return (static_cast<uint64_t>(static_cast<uint32_t>(cx)) << 32) |
           static_cast<uint32_t>(cz);
}

LodTerrainSystem::~LodTerrainSystem() {
    waitForTasks();
    releaseGpuMeshes();
}

void LodTerrainSystem::setSaveStore(IWorldStorage* store) {
    // Memory-backed worlds have no writable directory for the derived LOD cache.
    if (store && store->worldDirectory().empty()) store = nullptr;
    m_saveStore = store;
    m_cacheRoot = store ? store->worldDirectory() / "lod" / "r5" /
        ("d_" + std::to_string(static_cast<int>(m_generator
            ? m_generator->dimension() : DimensionId::Overworld)))
        : std::filesystem::path{};
    m_exactColumnsByX.clear();
    m_scannedCacheRoot.clear();
    if (store) scanExactCache();
}

void LodTerrainSystem::setTransientCacheRoot(const std::filesystem::path& root) {
    if (m_saveStore) return;
    waitForTasks();
    m_cacheRoot = root;
    m_exactColumnsByX.clear(); m_scannedCacheRoot.clear();
    if (!root.empty()) scanExactCache();
}

void LodTerrainSystem::reset(WorldGenerator* generator) {
    waitForTasks();
    releaseGpuMeshes();
    m_tiles.clear();
    m_desired.clear();
    clearReplicaColumns();
    m_submissions.clear();
    m_exactRevisions.clear();
    m_nearFallbackChunks.clear();
    m_requests.completions.clear();
    m_requests.exactCompletions.clear();
    m_cpuBytes = m_gpuBytes = 0;
    m_requests.tasksInFlight = 0;
    m_generator = generator;
    m_requests.nextRequestLevel = 0;
    if (m_saveStore && m_generator) {
        m_cacheRoot = m_saveStore->worldDirectory() / "lod" / "r5" /
            ("d_" + std::to_string(static_cast<int>(m_generator->dimension())));
    }
    ++m_requests.epoch;
    m_selectionDirty = true;
    if (m_saveStore) scanExactCache();
}

void LodTerrainSystem::configure(const LodSettings& settings) {
    if (settings == m_settings) return;
    const bool geometryChanged = settings.precision != m_settings.precision;
    const bool selectionChanged = geometryChanged ||
        settings.distanceChunks != m_settings.distanceChunks ||
        settings.enabled != m_settings.enabled;
    m_settings = settings;
    if (selectionChanged) {
        ++m_requests.epoch;
        m_selectionDirty = true;
        if (geometryChanged) {
            // Existing meshes remain valid approximations while the new span
            // budget rebuilds them. Keep them visible until replacements have
            // crossed the GPU upload boundary.
            for (auto& [key, tile] : m_tiles) {
                (void)key;
                tile->dirty = true;
            }
        }
    }
    if (!m_settings.enabled) {
        releaseGpuMeshes();
        m_tiles.clear();
        m_cpuBytes = 0;
        m_desired.clear();
        m_submissions.clear();
    } else if (selectionChanged && m_generator) {
        rebuildSelection();
        enqueueRequests();
        rebuildSubmissions();
    }
}

void LodTerrainSystem::scanExactCache() {
    if (m_cacheRoot == m_scannedCacheRoot) return;
    m_exactColumnsByX.clear();
    m_scannedCacheRoot = m_cacheRoot;
    std::error_code error;
    const auto directory = m_cacheRoot / "exact";
    if (!std::filesystem::is_directory(directory, error)) return;
    for (const auto& entry : std::filesystem::directory_iterator(directory, error)) {
        if (error || !entry.is_regular_file()) continue;
        int cx = 0, cz = 0;
        if (std::sscanf(entry.path().filename().string().c_str(), "c_%d_%d.lod", &cx, &cz) == 2)
            m_exactColumnsByX[cx].insert(cz);
    }
}

std::vector<std::pair<int, int>> LodTerrainSystem::exactChunksForTile(
    const LodTileKey& key) const {
    std::vector<std::pair<int, int>> result;
    const int chunksPerSide = 1 << key.level;
    const int minimumX = key.x * chunksPerSide;
    const int minimumZ = key.z * chunksPerSide;
    const int maximumX = minimumX + chunksPerSide;
    const int maximumZ = minimumZ + chunksPerSide;
    for (auto x = m_exactColumnsByX.lower_bound(minimumX);
         x != m_exactColumnsByX.end() && x->first < maximumX; ++x) {
        for (auto z = x->second.lower_bound(minimumZ);
             z != x->second.end() && *z < maximumZ; ++z)
            result.push_back({x->first, *z});
    }
    return result;
}

bool LodTerrainSystem::hasExactChunk(int cx, int cz) const {
    const auto found = m_exactColumnsByX.find(cx);
    return found != m_exactColumnsByX.end() &&
        found->second.count(cz) != 0;
}

void LodTerrainSystem::update(const glm::dvec3& playerPosition,
                              int nearDistanceChunks,
                              const std::vector<Chunk*>& activeChunks,
                              bool allowRefinements) {
    if (!m_settings.enabled || !m_generator) return;
    m_playerPosition = playerPosition;
    const int cx = static_cast<int>(std::floor(playerPosition.x / Config::CHUNK_SIZE_X));
    const int cz = static_cast<int>(std::floor(playerPosition.z / Config::CHUNK_SIZE_Z));
    bool jumped = false;
    if (cx != m_centerChunkX || cz != m_centerChunkZ ||
        nearDistanceChunks != m_nearDistanceChunks) {
        if (std::abs(cx - m_centerChunkX) > 8 ||
            std::abs(cz - m_centerChunkZ) > 8) {
            ++m_requests.epoch;
            jumped = true;
        }
        m_centerChunkX = cx;
        m_centerChunkZ = cz;
        m_nearDistanceChunks = nearDistanceChunks;
        m_selectionDirty = true;
    }
    std::unordered_set<uint64_t> nearFallbackChunks;
    const int64_t nearDistance2 = static_cast<int64_t>(nearDistanceChunks) *
        nearDistanceChunks;
    // ChunkStreamer allocates only a bounded number of chunks each frame.
    // Start with the complete target, including coordinates not allocated yet,
    // then remove the chunks whose replacement geometry is available.
    for (int dz = -nearDistanceChunks; dz <= nearDistanceChunks; ++dz) {
        for (int dx = -nearDistanceChunks; dx <= nearDistanceChunks; ++dx) {
            if (static_cast<int64_t>(dx) * dx +
                static_cast<int64_t>(dz) * dz <= nearDistance2)
                nearFallbackChunks.insert(packedChunkKey(cx + dx, cz + dz));
        }
    }
    for (const Chunk* chunk : activeChunks) {
        if (!chunk) continue;
        const int64_t dx = static_cast<int64_t>(chunk->cx) - cx;
        const int64_t dz = static_cast<int64_t>(chunk->cz) - cz;
        if (dx * dx + dz * dz > nearDistance2) continue;
        const bool renderable =
            chunk->lifecycle.load() == Chunk::LifecycleState::Renderable &&
            (!m_nearMeshReady || m_nearMeshReady(*chunk));
        if (renderable)
            nearFallbackChunks.erase(packedChunkKey(chunk->cx, chunk->cz));
    }
    if (nearFallbackChunks != m_nearFallbackChunks) {
        m_nearFallbackChunks = std::move(nearFallbackChunks);
        m_selectionDirty = true;
    }
    if (m_selectionDirty) rebuildSelection();
    if (jumped && !m_desired.empty()) {
        // Put one far silhouette tile into the bounded worker window first;
        // the normal round-robin then resumes its near-to-far work per level.
        m_requests.nextRequestLevel = std::max_element(
            m_desired.begin(), m_desired.end(),
            [](const Request& a, const Request& b) {
                return a.key.level < b.key.level;
            })->key.level;
    }
    enqueueRequests(allowRefinements);
    // Exact extraction is a refinement lane. Fill only capacity left after
    // missing/dirty LOD requests so exploration cannot permanently starve the
    // moving far-terrain frontier, especially on the one-worker preset.
    if (allowRefinements) observeExactChunks(activeChunks);
}

void LodTerrainSystem::invalidateTilesForChunk(int cx, int cz) {
    for (auto& [key, tile] : m_tiles) {
        const bool exactNeighborDependency = key.level == 0 &&
            std::abs(key.x - cx) <= 1 && std::abs(key.z - cz) <= 1;
        const int chunksPerSide = 1 << key.level;
        const int minimumX = key.x * chunksPerSide;
        const int minimumZ = key.z * chunksPerSide;
        const bool containsChunk = cx >= minimumX &&
            cx < minimumX + chunksPerSide && cz >= minimumZ &&
            cz < minimumZ + chunksPerSide;
        if (!containsChunk && !exactNeighborDependency) continue;
        // Stale-while-revalidate: never punch a visible hole while the exact
        // replacement is generated and waiting for its GPU upload budget.
        invalidateTile(*tile);
    }
}

void LodTerrainSystem::invalidateTile(Tile& tile) {
    tile.dirty = true;
    ++tile.sourceRevision;
    // Keep the displayed mesh, but never upload a queued replacement whose
    // input columns have already been superseded.
    if (tile.pendingData) {
        m_cpuBytes -= std::min(m_cpuBytes,
            tile.pendingData->memoryBytes() + tile.pendingMesh->uploadBytes());
        tile.pendingData.reset(); tile.pendingMesh.reset();
    }
}

void LodTerrainSystem::clearReplicaColumns() {
    m_replicaColumns.clear(); m_replicaBytes = 0;
    for (auto& entry : m_tiles) invalidateTile(*entry.second);
}
void LodTerrainSystem::applyReplicaColumns(const LodTileKey& key, uint64_t revision, const LodTileData& data) {
    if (m_saveStore || !isTileSelected(key)) return;
    auto found = m_replicaColumns.find(key);
    if (found != m_replicaColumns.end() && found->second.revision >= revision) return;
    const auto oldBytes = found == m_replicaColumns.end() ? 0 : found->second.data.memoryBytes();
    const auto newBytes = data.memoryBytes();
    if (m_replicaBytes - oldBytes + newBytes > 32 * 1024 * 1024) throw std::runtime_error("LAN LOD correction memory limit exceeded");
    m_replicaColumns[key] = {revision, data}; m_replicaBytes = m_replicaBytes - oldBytes + newBytes;
    const auto tile = m_tiles.find(key);
    if (tile != m_tiles.end()) invalidateTile(*tile->second);
}
