#pragma once

#include "world/BlockSaveData.h"
#include "world/RegionGenerationData.h"
#include <functional>
#include <optional>

class Chunk;

struct ChunkEntityLoadData;

// Main-thread side effects of streaming. Methods ending in Unlocked require
// the ChunkStore's unique lock, which ChunkStreamer holds during handoff.
class IChunkStreamingWorld {
public:
    virtual ~IChunkStreamingWorld() = default;
    virtual bool chunkPinned(int,int) const {return false;}
    virtual void retireChunkUnlocked(Chunk& chunk, bool keepWarm) = 0;
    virtual void installLoadedChunkDataUnlocked(
        int cx, int cz, const std::vector<BlockOverride>& overrides,
        const std::vector<PersistedBlockEntity>& entities,const std::vector<SavedBlockTick>& ticks) = 0;
    virtual void forEachOverrideInChunkUnlocked(
        int cx, int cz,
        const std::function<void(uint32_t, BlockId)>& visitor) const = 0;
    virtual bool overridesAppliedUnlocked(int cx, int cz) const = 0;
    virtual void applySavedChunkDataUnlocked(int cx, int cz) = 0;
    virtual void registerGeneratedBlockEntityUnlocked(
        int cx, int cz, uint32_t localIndex, BlockId id,
        StructureLootProfile lootProfile, uint64_t lootSeed,
        const RegionGenerationData::PendingBlock* metadata = nullptr) = 0;
    virtual void scheduleLoadedTorchesUnlocked(const Chunk& chunk) = 0;
    virtual void markStreamingLightDirty() = 0;
    virtual void scheduleStreamingFluid(const glm::ivec3& position) = 0;
    virtual void rebuildStreamingLightingIfDirty() = 0;
};
