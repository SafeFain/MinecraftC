#pragma once

#include "world/Block.h"
#include "world/BlockEntity.h"

#include <cstdint>

struct BlockOverride {
    uint32_t localIndex = 0;
    BlockId block = BlockId::AIR;
    bool persistentLeaf = false;
};

struct SavedBlockTick {
    uint32_t index=0, remaining=0;
    BlockId block=BlockId::AIR;
    bool support=false;
    uint64_t sequence=0, generation=0;
};
