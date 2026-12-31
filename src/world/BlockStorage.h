#pragma once

#include "world/BlockSaveData.h"
#include "world/PistonMotion.h"

// Durable simulation partitions. Regenerable bases, entity populations and
// filesystem locations belong to the optional streaming/storage adapter.
class IBlockStorage {
public:
    virtual ~IBlockStorage() = default;
    virtual void indexNetherPortal(const glm::ivec3&) const = 0;
    virtual std::vector<glm::ivec3> netherPortalsNear(const glm::dvec3&, int radius) const = 0;
    virtual void saveChunkOverrides(int chunkX, int chunkZ,
                            const std::vector<BlockOverride>& overrides) const = 0;
    virtual std::vector<BlockOverride> loadChunkOverrides(int chunkX, int chunkZ) const = 0;
    virtual void savePistonMotion(const Redstone::PistonMotion&) const = 0;
    virtual void erasePistonMotion(uint64_t id) const = 0;
    virtual std::vector<Redstone::PistonMotion> loadPistonMotions() const = 0;
    virtual void saveBlockEntities(int chunkX, int chunkZ,
                           const std::vector<PersistedBlockEntity>& entities,
                           const std::vector<SavedBlockTick>& ticks={}) const = 0;
    virtual std::vector<PersistedBlockEntity> loadBlockEntities(int chunkX, int chunkZ,
        std::vector<SavedBlockTick>* ticks=nullptr) const = 0;
};
