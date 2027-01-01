#include "world/LodInternal.h"
#include "world/WorldGenerator.h"
#include "plugins/ContentQueries.h"
#include "Config.h"

#include "world/BiomeMap.h"
#include "world/SurfaceRules.h"

using LodDetail::floorDiv;

namespace {
BlockId lodTreeFoliage(TreeType type) {
    switch (type) {
        case TreeType::BIRCH: return BlockId::BIRCH_LEAVES;
        case TreeType::SPRUCE: return BlockId::SPRUCE_LEAVES;
        case TreeType::JUNGLE: return BlockId::JUNGLE_LEAVES;
        case TreeType::ACACIA: return BlockId::ACACIA_LEAVES;
        case TreeType::CACTUS: return BlockId::CACTUS_BLOCK;
        default: return BlockId::LEAVES;
    }
}

BlockId lodTreeTrunk(TreeType type) {
    switch (type) {
        case TreeType::BIRCH: return BlockId::BIRCH_WOOD;
        case TreeType::SPRUCE: return BlockId::SPRUCE_WOOD;
        case TreeType::JUNGLE: return BlockId::JUNGLE_WOOD;
        case TreeType::ACACIA: return BlockId::ACACIA_WOOD;
        default: return BlockId::WOOD;
    }
}

int lodTreeRadius(TreeType type) {
    switch (type) {
        case TreeType::JUNGLE:
        case TreeType::ACACIA:
        case TreeType::SWAMP_OAK: return 3;
        case TreeType::CACTUS: return 0;
        default: return 2;
    }
}

bool hasFluidSpan(const LodColumn& column) {
    return std::any_of(column.spans.begin(), column.spans.end(),
        [](const LodSpan& span) { return isFluid(span.block); });
}

void samplePluginLod(const WorldGenerator& generator,int x,int z,int cellSize,LodColumn& column) {
    std::vector<MC_LodSpan> base;
    for(const auto& s:column.spans)base.push_back({s.bottom,s.top,static_cast<uint16_t>(s.block)});
    if(generator.isNether()) {
        column.spans.clear();
        for(const auto& s:generator.nether().spans(x+cellSize/2,z+cellSize/2))
            column.spans.push_back({static_cast<int16_t>(s.bottom),static_cast<int16_t>(s.top),s.block});
        return;
    }
    const auto sampled=generator.samplePluginLodColumn(x,z,cellSize,base);
    column.spans.clear();
    for(const auto& s:sampled)column.spans.push_back({static_cast<int16_t>(s.bottom),static_cast<int16_t>(s.top),static_cast<BlockId>(s.block)});
}
}

LodTileData buildApproximateLodTile(const WorldGenerator& generator,
                                    const LodTileKey& key) {
    LodTileData tile;
    const int cellSize = 1 << key.level;
    const int originX = key.x * LodTileData::SIDE * cellSize;
    const int originZ = key.z * LodTileData::SIDE * cellSize;
    for (int z = 0; z < LodTileData::SIDE; ++z) {
        for (int x = 0; x < LodTileData::SIDE; ++x) {
            int wx = originX + x * cellSize + cellSize / 2;
            int wz = originZ + z * cellSize + cellSize / 2;
            LodColumn& column = tile.at(x, z);
            if(generator.isNether()||generator.customGenerator()) {
                samplePluginLod(generator,wx-cellSize/2,wz-cellSize/2,cellSize,column);
                continue;
            }
            SurfaceColumn sample = generator.sampleTerrainColumn(wx, wz);
            // Narrow rivers and shallow pools often miss the single center
            // sample even though they cover a visible part of a fine LOD cell.
            // Select a deterministic wet sub-sample at nearby quarters, but
            // stop at coarse levels where widening it would create huge water
            // squares instead of useful distant detail.
            if (cellSize > 1 && cellSize <= 16 &&
                sample.waterLevel <= sample.height) {
                const int low = cellSize / 4;
                const int high = cellSize - 1 - low;
                constexpr std::array<std::array<int, 2>, 4> corners{{
                    {{0, 0}}, {{1, 0}}, {{0, 1}}, {{1, 1}}
                }};
                for (const auto& corner : corners) {
                    const int candidateX = originX + x * cellSize +
                        (corner[0] == 0 ? low : high);
                    const int candidateZ = originZ + z * cellSize +
                        (corner[1] == 0 ? low : high);
                    const SurfaceColumn candidate =
                        generator.sampleTerrainColumn(candidateX, candidateZ);
                    if (candidate.waterLevel <= candidate.height) continue;
                    sample = candidate;
                    wx = candidateX;
                    wz = candidateZ;
                    break;
                }
            }
            SurfaceRuleContext context;
            context.biome = sample.biome;
            context.archetype = sample.archetype;
            context.secondaryArchetype = sample.secondaryArchetype;
            context.height = sample.height;
            context.waterLevel = sample.waterLevel;
            context.slope = sample.slope;
            context.localRelief = sample.localRelief;
            context.primaryArchetypeWeight = sample.primaryArchetypeWeight;
            context.secondaryArchetypeWeight = sample.archetypeBlend;
            context.volcanicWeight = sample.volcanicWeight;
            context.craterWeight = sample.craterWeight;
            context.riverWeight = sample.riverWeight;
            context.river = sample.river;
            const SurfaceProfile surface = SurfaceRules::profile(
                generator.getSeed(), wx, wz, context);
            // The surface is a coarse height field, not a floating slab.
            // A short underground span exposes sky below tall neighboring
            // columns and at LOD ring cuts where the two samples disagree.
            column.spans.push_back({static_cast<int16_t>(Config::WORLD_MIN_Y),
                static_cast<int16_t>(sample.height), surface.top});
            if (sample.waterLevel > sample.height) {
                column.spans.push_back({static_cast<int16_t>(sample.height + 1),
                    static_cast<int16_t>(sample.waterLevel), BlockId::WATER});
            }
        }
    }

    // Preserve deterministic tree silhouettes in the two finest approximate
    // levels. Individual trees are intentionally omitted once a cell exceeds
    // eight blocks so a canopy can never become a giant distant cube.
    if (!generator.isNether() && !generator.customGenerator() && cellSize <= 8) {
        struct TreeOverlay {
            int bottom = Config::WORLD_MIN_Y;
            int top = Config::WORLD_MIN_Y - 1;
            BlockId block = BlockId::AIR;
        };
        std::array<TreeOverlay, LodTileData::SIDE * LodTileData::SIDE> overlays;
        constexpr int treePadding = 3;
        const int tileSize = LodTileData::SIDE * cellSize;
        const auto trees = generator.sampleLodTrees(
            originX - treePadding, originZ - treePadding,
            tileSize + treePadding * 2, tileSize + treePadding * 2);
        for (const auto& tree : trees) {
            const int radius = lodTreeRadius(tree.type);
            const int treeX = tree.localX - treePadding;
            const int treeZ = tree.localZ - treePadding;
            const int minimumX = std::max(0, floorDiv(treeX - radius, cellSize));
            const int maximumX = std::min(LodTileData::SIDE - 1,
                floorDiv(treeX + radius, cellSize));
            const int minimumZ = std::max(0, floorDiv(treeZ - radius, cellSize));
            const int maximumZ = std::min(LodTileData::SIDE - 1,
                floorDiv(treeZ + radius, cellSize));
            const bool cactus = tree.type == TreeType::CACTUS;
            const int bottom = tree.baseY + (cactus ? 1 :
                std::max(2, tree.trunkHeight - 2));
            const int top = tree.baseY + tree.trunkHeight + (cactus ? 0 : 2);
            if (!cactus) {
                const int trunkX = floorDiv(treeX, cellSize);
                const int trunkZ = floorDiv(treeZ, cellSize);
                if (trunkX >= 0 && trunkX < LodTileData::SIDE &&
                    trunkZ >= 0 && trunkZ < LodTileData::SIDE) {
                    LodColumn& trunkColumn = tile.at(trunkX, trunkZ);
                    trunkColumn.spans.push_back({
                        static_cast<int16_t>(tree.baseY + 1),
                        static_cast<int16_t>(bottom - 1), lodTreeTrunk(tree.type)});
                }
            }
            for (int z = minimumZ; z <= maximumZ; ++z) {
                for (int x = minimumX; x <= maximumX; ++x) {
                    TreeOverlay& overlay = overlays[static_cast<size_t>(
                        x + z * LodTileData::SIDE)];
                    if (top <= overlay.top) continue;
                    overlay = {bottom, top, lodTreeFoliage(tree.type)};
                }
            }
        }
        for (int z = 0; z < LodTileData::SIDE; ++z) {
            for (int x = 0; x < LodTileData::SIDE; ++x) {
                const TreeOverlay& overlay = overlays[static_cast<size_t>(
                    x + z * LodTileData::SIDE)];
                if (overlay.top < overlay.bottom) continue;
                LodColumn& column = tile.at(x, z);
                column.spans.push_back({static_cast<int16_t>(overlay.bottom),
                    static_cast<int16_t>(overlay.top), overlay.block});
                std::sort(column.spans.begin(), column.spans.end(),
                    [](const LodSpan& a, const LodSpan& b) {
                        return a.bottom < b.bottom;
                    });
            }
        }
    }
    if(!generator.customGenerator()&&!generator.generationConfig().modifiers.empty())
        for(int z=0;z<LodTileData::SIDE;++z)for(int x=0;x<LodTileData::SIDE;++x)
            samplePluginLod(generator,originX+x*cellSize,originZ+z*cellSize,cellSize,tile.at(x,z));
    return tile;
}

LodTileData extractExactLodChunk(const std::vector<uint16_t>& blocks) {
    LodTileData tile;
    if (blocks.size() != static_cast<size_t>(Config::CHUNK_VOLUME)) return tile;
    auto index = [](int x, int y, int z) {
        return x + z * Config::CHUNK_SIZE_X +
            Config::worldYToStorageY(y) * Config::CHUNK_SIZE_X * Config::CHUNK_SIZE_Z;
    };
    for (int z = 0; z < Config::CHUNK_SIZE_Z; ++z) {
        for (int x = 0; x < Config::CHUNK_SIZE_X; ++x) {
            LodColumn& column = tile.at(x, z);
            column.exact = true;
            int y = Config::WORLD_MIN_Y;
            while (y < Config::WORLD_MAX_Y) {
                BlockId block = static_cast<BlockId>(blocks[index(x, y, z)]);
                if (block == BlockId::AIR) { ++y; continue; }
                const int bottom = y;
                const BlockId runBlock = block;
                while (++y < Config::WORLD_MAX_Y) {
                    block = static_cast<BlockId>(blocks[index(x, y, z)]);
                    if (block != runBlock) break;
                }
                column.spans.push_back({static_cast<int16_t>(bottom),
                    static_cast<int16_t>(y - 1), runBlock});
            }
        }
    }
    return tile;
}

void refineLodColumn(LodColumn& approximate, const LodColumn& exact,
                     int cellSize, const Plugins::ContentState& registry) {
    // Fine approximate cells deliberately recover narrow water that their
    // center sample misses. A later exact center-column extraction must not
    // erase that sub-cell coverage, otherwise exploration alternates the same
    // coarse cell between its blue water surface and yellow seabed. Level zero
    // is already a one-block exact match and should always accept refinement.
    if (cellSize > 1 && hasFluidSpan(approximate) && !hasFluidSpan(exact))
        return;
    if (cellSize > 1 && !approximate.spans.empty() &&
        approximate.spans.front().bottom == Config::WORLD_MIN_Y) {
        // Coarse Overworld cells represent the surface. Copying an entire
        // exact column can replace that continuous base with a cave, a tree,
        // or only the last few runs allowed by the vertical span budget.
        const int surfaceY = approximate.spans.front().top;
        for (const LodSpan& span : exact.spans) {
            if (span.bottom <= surfaceY && span.top >= surfaceY &&
                getBlockProps(span.block, registry).solid) {
                approximate.spans.front().block = span.block;
                break;
            }
        }
        approximate.spans.erase(std::remove_if(approximate.spans.begin(),
            approximate.spans.end(), [surfaceY](const LodSpan& span) {
                return span.bottom > surfaceY && !isFluid(span.block);
            }), approximate.spans.end());
        std::vector<LodSpan> aboveSurface;
        for (const LodSpan& span : exact.spans) {
            if (span.bottom > surfaceY && !isFluid(span.block))
                aboveSurface.push_back(span);
        }
        // Low precision retains six spans. Reserve two for ground and water.
        constexpr size_t maxOverlays = 4;
        const size_t firstOverlay = aboveSurface.size() > maxOverlays
            ? aboveSurface.size() - maxOverlays : 0;
        approximate.spans.insert(approximate.spans.end(),
            aboveSurface.begin() + static_cast<std::ptrdiff_t>(firstOverlay),
            aboveSurface.end());
        std::sort(approximate.spans.begin(), approximate.spans.end(),
            [](const LodSpan& a, const LodSpan& b) {
                return a.bottom < b.bottom;
            });
        approximate.exact = true;
        return;
    }
    approximate = exact;
}

LodNeighborEdges sampleApproximateLodNeighborEdges(const WorldGenerator& generator,
                                     const LodTileKey& key) {
    LodNeighborEdges edges;
    const int cellSize = 1 << key.level;
    const int originX = key.x * LodTileData::SIDE * cellSize;
    const int originZ = key.z * LodTileData::SIDE * cellSize;
    for (int i = 0; i < LodTileData::SIDE; ++i) {
        for (int side = 0; side < 4; ++side) {
            const int cellX = side == 2 ? LodTileData::SIDE :
                side == 3 ? -1 : i;
            const int cellZ = side == 0 ? -1 :
                side == 1 ? LodTileData::SIDE : i;
            const int wx = originX + cellX * cellSize + cellSize / 2;
            const int wz = originZ + cellZ * cellSize + cellSize / 2;
            LodColumn& column = edges[static_cast<size_t>(side)][static_cast<size_t>(i)];
            if(generator.isNether()||generator.customGenerator()) {
                samplePluginLod(generator,wx-cellSize/2,wz-cellSize/2,cellSize,column);
                continue;
            }
            {
                SurfaceColumn sample = generator.sampleTerrainColumn(wx, wz);
                if (cellSize > 1 && cellSize <= 16 &&
                    sample.waterLevel <= sample.height) {
                    const int low = cellSize / 4;
                    const int high = cellSize - 1 - low;
                    for (int offsetZ : {low, high}) {
                        for (int offsetX : {low, high}) {
                            const SurfaceColumn candidate =
                                generator.sampleTerrainColumn(
                                    originX + cellX * cellSize + offsetX,
                                    originZ + cellZ * cellSize + offsetZ);
                            if (candidate.waterLevel > candidate.height) {
                                sample = candidate;
                                break;
                            }
                        }
                        if (sample.waterLevel > sample.height) break;
                    }
                }
                column.spans.push_back({static_cast<int16_t>(Config::WORLD_MIN_Y),
                    static_cast<int16_t>(sample.height), BlockId::STONE});
                if (sample.waterLevel > sample.height)
                    column.spans.push_back({static_cast<int16_t>(sample.height + 1),
                        static_cast<int16_t>(sample.waterLevel), BlockId::WATER});
            }
        }
    }
    if(!generator.customGenerator()&&!generator.generationConfig().modifiers.empty())
        for(int i=0;i<LodTileData::SIDE;++i)for(int side=0;side<4;++side) {
            const int x=side==2?LodTileData::SIDE:side==3?-1:i;
            const int z=side==0?-1:side==1?LodTileData::SIDE:i;
            samplePluginLod(generator,originX+x*cellSize,originZ+z*cellSize,cellSize,edges[side][i]);
        }
    return edges;
}
