#pragma once

#include "world/Chunk.h"
#include "world/ChunkMesh.h"
#include "world/SurfaceClimate.h"

// One slot per resident column. The owner thread alone creates and erases
// slots. A worker publishes to its pinned slot without touching the map.
struct ChunkMeshState {
    std::once_flag climateReady;
    SurfaceClimate surfaceClimate;
    uint64_t fluidMeshRevision() const {
        return m_fluidMeshRevision.load(std::memory_order_relaxed);
    }
    uint64_t nonFluidMeshRevision() const {
        return m_nonFluidMeshRevision.load(std::memory_order_relaxed);
    }
    uint64_t pendingNonFluidMeshRevision() const {
        return m_pendingNonFluidMeshRevision.load(std::memory_order_relaxed);
    }
    uint64_t pendingFluidMeshRevision() const {
        return m_pendingFluidMeshRevision.load(std::memory_order_relaxed);
    }
    uint64_t lastFluidMeshAttemptTick() const {
        return m_lastFluidMeshAttemptTick.load(std::memory_order_relaxed);
    }
    void markFluidMeshAttempt(uint64_t tick) {
        m_lastFluidMeshAttemptTick.store(tick, std::memory_order_relaxed);
    }
    void markFluidMeshRevision(uint64_t revision) {
        m_fluidMeshRevision.store(revision, std::memory_order_relaxed);
    }
    void markPendingFluidMeshRevision(uint64_t revision) {
        m_pendingFluidMeshRevision.store(revision, std::memory_order_relaxed);
    }
    void markPendingNonFluidMeshRevision(uint64_t revision) {
        m_pendingNonFluidMeshRevision.store(revision, std::memory_order_relaxed);
    }
    void markNonFluidMeshRevision(uint64_t revision) {
        m_nonFluidMeshRevision.store(revision, std::memory_order_relaxed);
    }

    // Double-buffered mesh
    ChunkMesh& getMesh() { return m_mesh; }
    const ChunkMesh& getMesh() const { return m_mesh; }
    std::mutex& getMeshMutex() { return m_meshMutex; }

    // Atomic flags for async mesh building
    std::atomic<bool> meshReady{false};      // worker finished building pending mesh
    std::atomic<bool> meshInProgress{false}; // worker is currently building
    ChunkMesh m_pendingMesh;                 // built by worker thread
    std::atomic<uint64_t> pendingMeshRevision{0};

    std::atomic<uint64_t> m_fluidMeshRevision{0};
    std::atomic<uint64_t> m_pendingFluidMeshRevision{0};
    std::atomic<uint64_t> m_nonFluidMeshRevision{0};
    std::atomic<uint64_t> m_pendingNonFluidMeshRevision{0};
    // UINT64_MAX means that no fluid-derived mesh snapshot has been
    // attempted yet; this keeps a real tick-0 attempt distinguishable.
    std::atomic<uint64_t> m_lastFluidMeshAttemptTick{
        std::numeric_limits<uint64_t>::max()};

    ChunkMesh m_mesh;
    std::mutex m_meshMutex;
};
