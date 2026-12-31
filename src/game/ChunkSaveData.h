#pragma once

#include "entity/EntityRecord.h"
#include "world/BlockSaveData.h"
#include "world/RegionGenerationData.h"

#include <optional>
#include <vector>

// Transient handoff only. An empty vector means a completed negative query.
struct ChunkEntityLoadData {
    std::vector<EntityRecord> entities;
    uint32_t populationVersion = 0;
    std::optional<std::vector<VillageSpawnRequest>> villageSpawns;
};

// One asynchronous read unit for a resident chunk. The generated terrain is
// optional because a cache miss must fall back to deterministic generation;
// the remaining vectors may be empty when the corresponding partition has
// never been written.
struct ChunkLoadBundle {
    std::vector<SavedBlockTick> ticks;
    std::optional<std::vector<uint16_t>> generated;
    std::vector<BlockOverride> overrides;
    std::vector<PersistedBlockEntity> blockEntities;
    std::vector<EntityRecord> entities;
    uint32_t entityPopulationVersion = 0;
};
