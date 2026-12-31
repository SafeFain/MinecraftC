#pragma once

#include "world/ChunkMeshPipeline.h"
#include "world/ChunkStore.h"
#include "world/LodTerrainSystem.h"

// Visibility of a piston transaction changes together for every touched mesh.
class WorldPresentation {
    friend class WorldRuntime;
    ~WorldPresentation() = default;
    WorldPresentation(IMeshSource& source, ChunkStore& store)
        : m_meshes(source, store), m_source(source), m_store(store) {
        m_lod.setNearMeshReady([this](const Chunk& chunk) {
            const auto& mesh = m_meshes.meshState(chunk).getMesh();
            return mesh.indexCount == 0 || mesh.gpuReady;
        });
    }
    std::set<std::pair<int, int>> m_atomicMeshes;
    ChunkMeshPipeline m_meshes;
    LodTerrainSystem m_lod;

private:
    IMeshSource& m_source;
    ChunkStore& m_store;

public:
    const ChunkMeshState& meshState(const Chunk& chunk) const { return m_meshes.meshState(chunk); }
    ChunkMeshState& prepareMesh(Chunk& chunk) { return m_meshes.prepareMesh(chunk); }
    void queueAtomicChunkMesh(int cx, int cz) { m_atomicMeshes.emplace(cx, cz); }

    // Enqueue mesh builds for dirty chunks (async via thread pool)
    void enqueueMeshBuilds(
        int maxInFlight = Config::CHUNK_MESH_TASKS_IN_FLIGHT) {
        if(!m_source.redstoneTickPending())m_meshes.enqueueMeshBuilds(maxInFlight);
    }

    // Check for completed async mesh builds and upload them to GPU.
    // maxUploads caps uploads per frame to avoid pipeline stalls.
    void processCompletedMeshes(IChunkMeshDevice* renderer, int maxUploads = 4,
                                size_t maxUploadBytes =
                                    Config::MESH_UPLOAD_BYTES_PER_FRAME) {
        if(!m_source.redstoneTickPending()) {
            m_meshes.processCompletedMeshes(renderer, maxUploads, maxUploadBytes);
            if(renderer && !m_atomicMeshes.empty()) {
                m_meshes.buildAtomicMeshes(renderer,m_atomicMeshes);
                m_atomicMeshes.clear();
            }
        }
    }

    // Synchronous build (for first frame or when thread pool unavailable)
    void buildMeshesSync(IChunkMeshDevice* renderer, int maxCount = 16) {
        m_meshes.buildMeshesSync(renderer, maxCount);
    }
    void invalidateGpuMeshes() {
        m_meshes.invalidateGpuMeshes();
        m_lod.releaseGpuMeshes(true);
    }
    void restoreGpuMeshes(IChunkMeshDevice* renderer = nullptr) {
        m_meshes.restoreGpuMeshes();
        m_lod.processCompleted(renderer);
    }

    std::vector<LodTileKey> selectedLodTiles() const { return m_lod.selectedTiles(); }
    void applyReplicaLod(const LodTileKey& key, uint64_t revision, const LodTileData& data) { m_lod.applyReplicaColumns(key, revision, data); }
    void clearReplicaLod() { m_lod.clearReplicaColumns(); }
    void setReplicaLodCache(const std::filesystem::path& root) { m_lod.setTransientCacheRoot(root); }
    void configureLod(const LodSettings& settings) { m_lod.configure(settings); }
    void updateLod(const glm::dvec3& playerPosition,
                   bool allowRefinements = true) {
        m_lod.update(playerPosition, m_source.renderDistance(),
                     m_store.activeChunks(), allowRefinements);
    }
    bool lodCoverageReady() const { return m_lod.coverageReady(); }
    float lodCoverageFraction() const { return m_lod.coverageFraction(); }
    void processCompletedLod(IChunkMeshDevice* renderer,
                             bool allowRefinements = true) {
        m_lod.processCompleted(renderer, allowRefinements);
    }
    const std::vector<LodRenderSubmission>& lodSubmissions() const {
        return m_lod.submissions();
    }
    bool lodEnabled() const { return m_lod.enabled(); }
    int lodDistanceChunks() const { return m_lod.distanceChunks(); }
};
