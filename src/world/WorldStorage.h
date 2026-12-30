#pragma once

#include "game/ChunkSaveData.h"
#include "world/PistonMotion.h"

#include <filesystem>
#include <memory>

// A worker session owns its lifetime and may outlive a dimension switch.
// Persisted changes must not be discarded if the generated base is missing.
class IWorldStorage {
public:
    virtual ~IWorldStorage() = default;
    virtual std::shared_ptr<const IWorldStorage> workerSession() const = 0;
    // Empty disables the optional on-disk LOD cache.
    virtual const std::filesystem::path& worldDirectory() const = 0;
    virtual void indexNetherPortal(const glm::ivec3&) const = 0;
    virtual std::vector<glm::ivec3> netherPortalsNear(const glm::dvec3&, int radius) const = 0;
    virtual void saveChunkOverrides(int chunkX, int chunkZ,
                            const std::vector<BlockOverride>& overrides) const = 0;
    virtual std::vector<BlockOverride> loadChunkOverrides(int chunkX, int chunkZ) const = 0;
    virtual void saveGeneratedChunk(int chunkX, int chunkZ,
                            const std::vector<uint16_t>& blocks,
                            uint32_t generationVersion,uint64_t generationFingerprint=0) const = 0;
    virtual std::optional<std::vector<uint16_t>> loadGeneratedChunk(
        int chunkX, int chunkZ, uint32_t generationVersion,uint64_t generationFingerprint=0) const = 0;
    virtual ChunkLoadBundle loadChunkLoadBundle(
        int chunkX, int chunkZ, uint32_t generationVersion,uint64_t generationFingerprint=0) const = 0;
    virtual void savePistonMotion(const Redstone::PistonMotion&) const = 0;
    virtual void erasePistonMotion(uint64_t id) const = 0;
    virtual std::vector<Redstone::PistonMotion> loadPistonMotions() const = 0;
    virtual void saveBlockEntities(int chunkX, int chunkZ,
                           const std::vector<PersistedBlockEntity>& entities,
                           const std::vector<SavedBlockTick>& ticks={}) const = 0;
    virtual std::vector<PersistedBlockEntity> loadBlockEntities(int chunkX, int chunkZ,
        std::vector<SavedBlockTick>* ticks=nullptr) const = 0;
};
