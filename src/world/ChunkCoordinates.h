#pragma once
#include "Config.h"
#include <cmath>
#include <array>

namespace ChunkCoordinates {
inline constexpr std::array<std::array<int, 2>, 8>
        NEIGHBOR_DEPENDENCY_OFFSETS{{
            {{-1, -1}}, {{0, -1}}, {{1, -1}},
            {{-1,  0}},             {{1,  0}},
            {{-1,  1}}, {{0,  1}}, {{1,  1}}
        }};

inline int worldToChunkX(double wx) {
    return static_cast<int>(std::floor(wx / Config::CHUNK_SIZE_X));
}
inline int worldToChunkZ(double wz) {
    return static_cast<int>(std::floor(wz / Config::CHUNK_SIZE_Z));
}
}
