#pragma once

#include <cstdint>

// Only the device knows what this residency token refers to. The CPU mesh
// retains it across geometry swaps until the device replaces or releases it.
struct RenderMeshHandle {
    uint32_t value = 0;
    explicit operator bool() const { return value != 0; }
    friend bool operator==(RenderMeshHandle a, RenderMeshHandle b) {
        return a.value == b.value;
    }
};

struct ChunkMesh;

class IChunkMeshDevice {
public:
    virtual ~IChunkMeshDevice() = default;
    virtual void uploadChunkMesh(ChunkMesh&) = 0;
    virtual void releaseChunkMesh(ChunkMesh&) = 0;
};
