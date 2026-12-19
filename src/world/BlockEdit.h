#pragma once
#include "world/Block.h"
#include <glm/glm.hpp>

// Generated and restored data are installed on unpublished chunks. Live
// edits use world coordinates and publish through the world transaction.
enum class BlockEditMode { Normal, Atomic, Bulk, Explosion, Generation, Restore };

struct BlockEdit {
    glm::ivec3 position;
    BlockId block;
};
