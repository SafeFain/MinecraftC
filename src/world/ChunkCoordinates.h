#pragma once
#include "Config.h"
#include <cmath>

namespace ChunkCoordinates {
inline int worldToChunkX(double wx) {
    return static_cast<int>(std::floor(wx / Config::CHUNK_SIZE_X));
}
inline int worldToChunkZ(double wz) {
    return static_cast<int>(std::floor(wz / Config::CHUNK_SIZE_Z));
}
}
