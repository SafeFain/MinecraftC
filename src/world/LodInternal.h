#pragma once

#include "world/LodTerrainSystem.h"
#include <algorithm>

namespace LodDetail {
inline int floorDiv(int value, int divisor) {
    int quotient = value / divisor;
    if (value % divisor < 0) --quotient;
    return quotient;
}

inline bool isFullyExact(const LodTileData& data) {
    return std::all_of(data.columns.begin(), data.columns.end(),
        [](const LodColumn& column) { return column.exact; });
}

bool writeTileFile(const std::filesystem::path& path, const LodTileKey& key,
                   const WorldGenerator& generator, const LodTileData& tile,bool exact=false);
bool readTileFile(const std::filesystem::path& path, const LodTileKey& expected,
                  const WorldGenerator& generator, LodTileData& tile,bool exact=false);
std::filesystem::path tilePath(const std::filesystem::path& root,
                               const LodTileKey& key);
std::filesystem::path exactPath(const std::filesystem::path& root, int cx, int cz);
LodExactNeighborTiles readExactNeighbors(const std::filesystem::path& root,
                                         const WorldGenerator& generator,
                                         int cx, int cz);
void overlayExactChunks(LodTileData& tile, const LodTileKey& key,
                        const std::filesystem::path& root,
                        const WorldGenerator& generator,
                        const std::vector<std::pair<int, int>>& exactChunks);
} // namespace LodDetail
