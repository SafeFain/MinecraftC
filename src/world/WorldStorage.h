#pragma once

#include "game/ChunkSaveData.h"
#include "world/BlockStorage.h"

#include <filesystem>
#include <memory>

// A worker session owns its lifetime and may outlive a dimension switch.
// Persisted changes must not be discarded if the generated base is missing.
class IWorldStorage : public IBlockStorage {
public:
    ~IWorldStorage() override = default;
    virtual std::shared_ptr<const IWorldStorage> workerSession() const = 0;
    // Empty disables the optional on-disk LOD cache.
    virtual const std::filesystem::path& worldDirectory() const = 0;
    virtual void saveGeneratedChunk(int chunkX, int chunkZ,
                            const std::vector<uint16_t>& blocks,
                            uint32_t generationVersion,uint64_t generationFingerprint=0) const = 0;
    virtual std::optional<std::vector<uint16_t>> loadGeneratedChunk(
        int chunkX, int chunkZ, uint32_t generationVersion,uint64_t generationFingerprint=0) const = 0;
    virtual ChunkLoadBundle loadChunkLoadBundle(
        int chunkX, int chunkZ, uint32_t generationVersion,uint64_t generationFingerprint=0) const = 0;
};
