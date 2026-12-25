#include "TestSupport.h"
#include "HeavenContentFixture.h"
#include "world/HeightPipeline.h"
#include "world/Noise.h"
#include "world/TreeGenerator.h"
#include "world/StructureGenerator.h"
#include "world/WorldGenerator.h"
#include "world/VillageLayout.h"
#include "world/RegionGenerator.h"
#include "world/SurfaceRules.h"
#include "world/Chunk.h"
#include "world/ChunkMesh.h"
#include "world/ChunkMeshBuilder.h"
#include "world/BiomeLocator.h"
#include "world/BiomeBlockLogic.h"
#include "Config.h"

#include <cstdlib>
#include <chrono>
#include <array>
#include <algorithm>
#include <cmath>
#include <iostream>
#include <limits>
#include <map>
#include <memory>
#include <set>
#include <tuple>
#include <vector>

namespace {
void require(bool condition, const char* message) {
    if (!condition) {
        std::cerr << "FAILED: " << message << '\n';
        std::exit(1);
    }
}

using TreeKey = std::tuple<int, int, int, int, int>;
}

#include "BiomeSurfaceScenarios.h"
#include "OverworldStructureScenarios.h"
#include "VillageLayoutScenarios.h"

void testOverworld() {
    const auto nearest = locateNearestBiome(glm::ivec2(0, 0), Biome::PLAINS,
        [](int x, int z) { return x >= 48 && z >= -16 && z <= 16
            ? Biome::PLAINS : Biome::FOREST; }, 128, 32);
    require(nearest && nearest->x == 48 && nearest->y == 0,
            "biome locator did not refine the nearest sampled biome");

    require(shouldRenderCubeFace(BlockId::STONE, BlockId::ICE) &&
            shouldRenderCubeFace(BlockId::DIRT, BlockId::LEAVES),
            "opaque terrain faces remain behind non-opaque solid blocks");
    require(!shouldRenderCubeFace(BlockId::ICE, BlockId::STONE) &&
            !shouldRenderCubeFace(BlockId::LEAVES, BlockId::LEAVES),
            "non-opaque interfaces avoid duplicate and internal faces");
    constexpr uint64_t seed = 1234567890ULL;
    Noise legacy(seed);
    HeightPipeline terrain(legacy, seed);

    // v7 selected macro-anchor types with query-point climate and produced a
    // 70-block wall between these two adjacent user-reported columns.
    constexpr uint64_t faultSeed = 8804448447376879172ULL;
    Noise faultLegacy(faultSeed);
    HeightPipeline faultTerrain(faultLegacy, faultSeed);
    const SurfaceColumn faultLeft = faultTerrain.sampleColumn(198, 456);
    const SurfaceColumn faultRight = faultTerrain.sampleColumn(199, 456);
    require(std::abs(faultLeft.height - faultRight.height) <= 8,
            "user seed retained the v7 macro-archetype height wall");
    require(faultLeft.localRelief <= 8 && faultRight.localRelief <= 8,
            "user seed reports excessive true local relief after routing");

    // At this v8 Voronoi boundary the primary and secondary archetypes swap
    // order. The blended height must remain continuous and independent of
    // which candidate is evaluated first.
    constexpr uint64_t orderingFaultSeed = 2031523183801237062ULL;
    Noise orderingLegacy(orderingFaultSeed);
    HeightPipeline orderingTerrain(orderingLegacy, orderingFaultSeed);
    const SurfaceColumn orderingBefore = orderingTerrain.sampleColumn(68, -49);
    const SurfaceColumn orderingAfter = orderingTerrain.sampleColumn(68, -48);
    require(orderingBefore.archetype != orderingAfter.archetype,
            "archetype-order regression did not cross the expected boundary");
    require(orderingBefore.secondaryArchetype == orderingAfter.archetype,
            "archetype-order regression lost the swapped candidate");
    require(std::abs(orderingBefore.height - orderingAfter.height) <= 4,
            "archetype-order swap produced a local height wall");
    require(orderingBefore.localRelief <= 4 && orderingAfter.localRelief <= 4,
            "archetype-order swap produced excessive local relief");

    constexpr int orderingWindowSize = 256;
    constexpr int orderingWindowX = -60;
    constexpr int orderingWindowZ = -177;
    std::vector<RegionGenerationData::ColumnInfo> orderingWindow(
        orderingWindowSize * orderingWindowSize);
    orderingTerrain.computePaddedRegion(
        orderingWindowX, orderingWindowZ, orderingWindowSize,
        orderingWindowSize, 0, orderingWindow.data());
    size_t orderingOrdinaryEdges = 0;
    for (int z = 0; z < orderingWindowSize; ++z) {
        for (int x = 0; x < orderingWindowSize; ++x) {
            const auto& center = orderingWindow[
                static_cast<size_t>(z) * orderingWindowSize + x];
            if (x + 1 < orderingWindowSize) {
                const auto& east = orderingWindow[
                    static_cast<size_t>(z) * orderingWindowSize + x + 1];
                if (center.densityWeight < 0.05f &&
                    east.densityWeight < 0.05f) {
                    require(std::abs(center.height - east.height) <= 8,
                            "ordering-fault window retained an ordinary wall");
                    ++orderingOrdinaryEdges;
                }
            }
            if (z + 1 < orderingWindowSize) {
                const auto& south = orderingWindow[
                    static_cast<size_t>(z + 1) * orderingWindowSize + x];
                if (center.densityWeight < 0.05f &&
                    south.densityWeight < 0.05f) {
                    require(std::abs(center.height - south.height) <= 8,
                            "ordering-fault window retained an ordinary wall");
                    ++orderingOrdinaryEdges;
                }
            }
        }
    }
    require(orderingOrdinaryEdges > 0,
            "ordering-fault window contained no ordinary terrain edges");

    // Four macro anchors meet near this user-reported column. Truncating the
    // blend to three candidates discarded a still-significant coastal-cliff
    // contribution when the candidate ranks changed, producing straight
    // radial height and density seams.
    constexpr uint64_t junctionFaultSeed = 7803446839731492329ULL;
    Noise junctionLegacy(junctionFaultSeed);
    HeightPipeline junctionTerrain(junctionLegacy, junctionFaultSeed);
    const SurfaceColumn junctionWest = junctionTerrain.sampleColumn(-121, -541);
    const SurfaceColumn junctionCenter = junctionTerrain.sampleColumn(-120, -541);
    const SurfaceColumn junctionEast = junctionTerrain.sampleColumn(-119, -541);
    const SurfaceColumn junctionNorth = junctionTerrain.sampleColumn(-120, -542);
    const SurfaceColumn junctionSouth = junctionTerrain.sampleColumn(-120, -540);
    require(junctionWest.secondaryArchetype !=
                junctionCenter.secondaryArchetype &&
            junctionCenter.secondaryArchetype !=
                junctionSouth.secondaryArchetype,
            "multi-anchor regression no longer crosses the expected ranks");
    const std::array<SurfaceColumn, 5> junctionColumns{{
        junctionWest, junctionCenter, junctionEast,
        junctionNorth, junctionSouth
    }};
    for (const SurfaceColumn& column : junctionColumns)
        require(column.localRelief <= 8,
                "multi-anchor junction retained excessive local relief");
    auto requireJunctionEdge = [](const SurfaceColumn& first,
                                  const SurfaceColumn& second) {
        require(std::abs(first.height - second.height) <= 8,
                "multi-anchor junction retained a height seam");
        require(std::abs(first.nominalHeight - second.nominalHeight) <= 8,
                "multi-anchor junction retained a nominal-height seam");
        require(std::abs(first.densityWeight - second.densityWeight) <= 0.08f,
                "multi-anchor junction retained a density-weight seam");
    };
    requireJunctionEdge(junctionWest, junctionCenter);
    requireJunctionEdge(junctionCenter, junctionEast);
    requireJunctionEdge(junctionNorth, junctionCenter);
    requireJunctionEdge(junctionCenter, junctionSouth);

    constexpr int junctionWindowSize = 256;
    constexpr int junctionWindowX = -248;
    constexpr int junctionWindowZ = -669;
    std::vector<RegionGenerationData::ColumnInfo> junctionWindow(
        junctionWindowSize * junctionWindowSize);
    junctionTerrain.computePaddedRegion(
        junctionWindowX, junctionWindowZ, junctionWindowSize,
        junctionWindowSize, 0, junctionWindow.data());
    int maxJunctionNominalDelta = 0;
    int maxJunctionNominalX = 0;
    int maxJunctionNominalZ = 0;
    float maxJunctionDensityDelta = 0.0f;
    int maxJunctionDensityX = 0;
    int maxJunctionDensityZ = 0;
    auto recordSmoothMacroEdge = [&](const auto& first, const auto& second,
                                     int worldX, int worldZ) {
        if (first.volcanicWeight >= 0.05f ||
            second.volcanicWeight >= 0.05f ||
            first.riverWeight >= 0.16f || second.riverWeight >= 0.16f)
            return;
        const int nominalDelta = std::abs(
            first.nominalHeight - second.nominalHeight);
        if (nominalDelta > maxJunctionNominalDelta) {
            maxJunctionNominalDelta = nominalDelta;
            maxJunctionNominalX = worldX;
            maxJunctionNominalZ = worldZ;
        }
        const float densityDelta = std::abs(
            first.densityWeight - second.densityWeight);
        if (densityDelta > maxJunctionDensityDelta) {
            maxJunctionDensityDelta = densityDelta;
            maxJunctionDensityX = worldX;
            maxJunctionDensityZ = worldZ;
        }
    };
    for (int z = 0; z < junctionWindowSize; ++z) {
        for (int x = 0; x < junctionWindowSize; ++x) {
            const auto& center = junctionWindow[
                static_cast<size_t>(z) * junctionWindowSize + x];
            if (x + 1 < junctionWindowSize) {
                const auto& east = junctionWindow[
                    static_cast<size_t>(z) * junctionWindowSize + x + 1];
                recordSmoothMacroEdge(
                    center, east, junctionWindowX + x,
                    junctionWindowZ + z);
            }
            if (z + 1 < junctionWindowSize) {
                const auto& south = junctionWindow[
                    static_cast<size_t>(z + 1) * junctionWindowSize + x];
                recordSmoothMacroEdge(
                    center, south, junctionWindowX + x,
                    junctionWindowZ + z);
            }
        }
    }
    if (maxJunctionNominalDelta > 12) {
        std::cerr << "multi-anchor max nominal delta "
                  << maxJunctionNominalDelta << " near ("
                  << maxJunctionNominalX << ',' << maxJunctionNominalZ
                  << ")\n";
    }
    require(maxJunctionNominalDelta <= 12,
            "multi-anchor window retained a nominal-height wall");
    if (maxJunctionDensityDelta > 0.12f) {
        std::cerr << "multi-anchor max density delta "
                  << maxJunctionDensityDelta << " near ("
                  << maxJunctionDensityX << ',' << maxJunctionDensityZ
                  << ")\n";
    }
    require(maxJunctionDensityDelta <= 0.12f,
            "multi-anchor window retained a density-weight wall");

    // The four principal cross-sections through the junction must remain
    // walkable even though the diagnostic archetype labels change along them.
    constexpr int junctionCenterIndex = 128;
    constexpr int junctionSectionRadius = 32;
    auto junctionAt = [&](int x, int z) -> const auto& {
        return junctionWindow[
            static_cast<size_t>(z) * junctionWindowSize + x];
    };
    for (int offset = -junctionSectionRadius;
         offset < junctionSectionRadius; ++offset) {
        const int a = junctionCenterIndex + offset;
        const int b = a + 1;
        require(std::abs(junctionAt(a, junctionCenterIndex).height -
                         junctionAt(b, junctionCenterIndex).height) <= 8,
                "multi-anchor east-west section retained a wall");
        require(std::abs(junctionAt(junctionCenterIndex, a).height -
                         junctionAt(junctionCenterIndex, b).height) <= 8,
                "multi-anchor north-south section retained a wall");
        require(std::abs(junctionAt(a, a).height -
                         junctionAt(b, b).height) <= 8,
                "multi-anchor northwest-southeast section retained a wall");
        require(std::abs(junctionAt(a, 2 * junctionCenterIndex - a).height -
                         junctionAt(b, 2 * junctionCenterIndex - b).height) <= 8,
                "multi-anchor southwest-northeast section retained a wall");
    }

    size_t volcanicTopCount = 0;
    size_t basaltTopCount = 0;
    bool solidBasaltWindow = false;
    for (int windowZ = -256; windowZ < 256; windowZ += 32) {
        for (int windowX = -256; windowX < 256; windowX += 32) {
            bool allBasalt = true;
            for (int z = windowZ; z < windowZ + 32; ++z) {
                for (int x = windowX; x < windowX + 32; ++x) {
                    const float distance = std::sqrt(
                        static_cast<float>(x * x + z * z));
                    const float volcanicWeight = std::max(
                        0.0f, 1.0f - distance / 256.0f);
                    if (volcanicWeight < 0.58f) {
                        allBasalt = false;
                        continue;
                    }
                    const SurfaceRuleContext context{
                        Biome::VOLCANIC_HIGHLANDS,
                        TerrainArchetype::VOLCANIC_CALDERA, 142,
                        Config::SEA_LEVEL,
                        0.35f + 0.40f * std::abs(std::sin(
                            static_cast<float>(x) * 0.031f)),
                        2, 1.0f, volcanicWeight,
                        std::max(0.0f, 1.0f - distance / 72.0f),
                        0.0f, false
                    };
                    const BlockId top = SurfaceRules::profile(
                        faultSeed, x, z, context).top;
                    require(top != BlockId::OBSIDIAN,
                            "natural volcanic surface generated obsidian");
                    ++volcanicTopCount;
                    if (top == BlockId::BASALT) ++basaltTopCount;
                    else allBasalt = false;
                }
            }
            solidBasaltWindow = solidBasaltWindow || allBasalt;
        }
    }
    require(basaltTopCount * 100 >= volcanicTopCount * 15 &&
            basaltTopCount * 100 <= volcanicTopCount * 40,
            "volcanic highland basalt top ratio left the 15-40 percent band");
    require(!solidBasaltWindow,
            "volcanic surface produced a solid 32x32 basalt window");

    constexpr int faultWindowSize = 512;
    constexpr int faultWindowX = -57;
    constexpr int faultWindowZ = 200;
    std::vector<RegionGenerationData::ColumnInfo> faultWindow(
        faultWindowSize * faultWindowSize);
    faultTerrain.computePaddedRegion(
        faultWindowX, faultWindowZ, faultWindowSize, faultWindowSize, 0,
        faultWindow.data());
    size_t ordinaryEdges = 0;
    size_t gentleEdges = 0;
    for (int z = 0; z < faultWindowSize; ++z) {
        for (int x = 0; x < faultWindowSize; ++x) {
            const auto& center = faultWindow[
                static_cast<size_t>(z) * faultWindowSize + x];
            if (x + 1 < faultWindowSize) {
                const auto& east = faultWindow[
                    static_cast<size_t>(z) * faultWindowSize + x + 1];
                if (center.densityWeight < 0.05f &&
                    east.densityWeight < 0.05f) {
                    const int difference = std::abs(center.height - east.height);
                    require(difference <= 12,
                            "ordinary terrain retained an adjacent height wall");
                    ++ordinaryEdges;
                    if (difference <= 4) ++gentleEdges;
                }
            }
            if (z + 1 < faultWindowSize) {
                const auto& south = faultWindow[
                    static_cast<size_t>(z + 1) * faultWindowSize + x];
                if (center.densityWeight < 0.05f &&
                    south.densityWeight < 0.05f) {
                    const int difference = std::abs(center.height - south.height);
                    require(difference <= 12,
                            "ordinary terrain retained an adjacent height wall");
                    ++ordinaryEdges;
                    if (difference <= 4) ++gentleEdges;
                }
            }
            if (x > 0 && x + 1 < faultWindowSize &&
                z > 0 && z + 1 < faultWindowSize) {
                bool isolated = true;
                for (int dz = -1; dz <= 1; ++dz) {
                    for (int dx = -1; dx <= 1; ++dx) {
                        if (dx == 0 && dz == 0) continue;
                        const auto& neighbor = faultWindow[
                            static_cast<size_t>(z + dz) * faultWindowSize +
                            x + dx];
                        isolated = isolated &&
                            center.height - neighbor.height > 24;
                    }
                }
                require(!isolated,
                        "terrain produced an isolated 24-block column");
            }
        }
    }
    require(gentleEdges * 1000 >= ordinaryEdges * 999,
            "fewer than 99.9 percent of ordinary adjacent edges are gentle");

    // Point sampling is repeatable, bounded, and seed-sensitive.
    Noise otherLegacy(987654321ULL);
    HeightPipeline other(otherLegacy, 987654321ULL);
    bool seedDiffers = false;
    std::set<Biome> observedBiomes;
    std::set<TerrainArchetype> observedArchetypes;
    std::array<int, BIOME_COUNT> biomeCounts{};
    int riverColumns = 0;
    int maxTerrainHeight = Config::WORLD_MIN_Y;
    int overhangColumns = 0;
    int cappedColumns = 0;
    int sampledColumns = 0;
    int maxBasinUpstream = 0;
    bool foundInlandLake = false;
    for (int z = -2048; z <= 2048; z += 8) {
        for (int x = -2048; x <= 2048; x += 8) {
            SurfaceColumn a = terrain.sampleColumn(x, z);
            SurfaceColumn b = terrain.sampleColumn(x, z);
            require(a.height == b.height && a.biome == b.biome &&
                    a.river == b.river, "same seed point sample changed");
            require(a.height >= Config::TERRAIN_MIN_HEIGHT &&
                    a.height <= Config::TERRAIN_MAX_HEIGHT,
                    "terrain height outside world");
            observedBiomes.insert(a.biome);
            observedArchetypes.insert(a.archetype);
            ++sampledColumns;
            if (a.height == Config::TERRAIN_MAX_HEIGHT) ++cappedColumns;
            ++biomeCounts[static_cast<size_t>(a.biome)];
            maxTerrainHeight = std::max(maxTerrainHeight, a.height);
            if (a.mountainFactor > 0.55f) {
                for (int y = a.nominalHeight - 20; y <= a.height; ++y) {
                    if (terrain.isTerrainSolid(x, y, z, a) &&
                        !terrain.isTerrainSolid(x, y - 1, z, a)) {
                        ++overhangColumns;
                        break;
                    }
                }
            }
            if (a.river) ++riverColumns;
            maxBasinUpstream = std::max(
                maxBasinUpstream, static_cast<int>(a.basin.upstreamSize));
            foundInlandLake = foundInlandLake ||
                (a.basin.inlandLake && a.climate.continentalness > -0.13f);
            SurfaceColumn changed = other.sampleColumn(x, z);
            if (a.height != changed.height || a.biome != changed.biome ||
                a.river != changed.river) seedDiffers = true;
        }
    }
    require(seedDiffers, "different seeds produced identical surface");
    require(observedBiomes.size() >= 6, "surface lacks biome diversity");
    require(observedArchetypes.size() >= 12,
            "surface lacks macro terrain archetype diversity");
    require(cappedColumns * 1000 < sampledColumns,
            "too many terrain columns were clipped at the build ceiling");
    require(biomeCounts[static_cast<size_t>(Biome::SWAMP)] >= 100 &&
            biomeCounts[static_cast<size_t>(Biome::JUNGLE)] >= 100 &&
            biomeCounts[static_cast<size_t>(Biome::BADLANDS)] >= 100,
            "uncommon inland biomes are too sparse across the exploration sample");
    require(riverColumns > 0, "surface router produced no rivers");
    require(maxBasinUpstream >= 4,
            "basin graph produced no multi-tributary confluence");
    require(foundInlandLake,
            "basin graph produced no deterministic inland lake");
    require(maxTerrainHeight >= 160, "terrain router produced no tall mountains");
    require(overhangColumns > 0, "mountain density produced no overhangs");

    // The complete v8 routing matrix is reachable across several seeds without
    // requiring request-order randomness or enormous contiguous biome scales.
    std::set<Biome> allBiomes = observedBiomes;
    std::set<TerrainArchetype> allArchetypes = observedArchetypes;
    constexpr uint64_t diversitySeeds[] = {
        1, 42, 8675309, 0xDEADBEEFULL, 0x123456789ABCDEF0ULL,
        999999937, 3141592653ULL
    };
    for (const uint64_t diversitySeed : diversitySeeds) {
        Noise diversityLegacy(diversitySeed);
        HeightPipeline diversity(diversityLegacy, diversitySeed);
        std::set<Biome> localBiomes;
        std::set<TerrainArchetype> localArchetypes;
        std::set<TerrainArchetype> localLandArchetypes;
        for (int z = -4096; z <= 4096; z += 64) {
            for (int x = -4096; x <= 4096; x += 64) {
                const SurfaceColumn column = diversity.sampleColumn(x, z);
                localBiomes.insert(column.biome);
                localArchetypes.insert(column.archetype);
                if (column.archetype != TerrainArchetype::DEEP_OCEAN_TRENCH &&
                    column.archetype != TerrainArchetype::ISLAND_ARC &&
                    column.archetype != TerrainArchetype::COASTAL_CLIFFS)
                    localLandArchetypes.insert(column.archetype);
            }
        }
        require(localBiomes.size() >= 12,
                "a fixed seed exposes too few nearby biomes");
        require(localLandArchetypes.size() >= 8,
                "a fixed seed exposes too few nearby land archetypes");
        allBiomes.insert(localBiomes.begin(), localBiomes.end());
        allArchetypes.insert(localArchetypes.begin(), localArchetypes.end());
    }
    if (allBiomes.size() != BIOME_COUNT) {
        std::cerr << "missing biomes:";
        for (int raw = 0; raw < BIOME_COUNT; ++raw)
            if (allBiomes.count(static_cast<Biome>(raw)) == 0)
                std::cerr << ' ' << biomeCommandName(static_cast<Biome>(raw));
        std::cerr << '\n';
    }
    require(allBiomes.size() == BIOME_COUNT,
            "not every v8 biome is reachable across the distribution sample");
    require(allArchetypes.size() == TERRAIN_ARCHETYPE_COUNT,
            "not every v8 terrain archetype is reachable across the distribution sample");

    // Padded-region output and direct point queries are byte-for-byte equal,
    // including negative world coordinates.
    RegionGenerationData region;
    region.worldOriginX = -48;
    region.worldOriginZ = -32;
    region.regionSizeBlocks = 48;
    region.padding = 6;
    region.paddedWidth = 60;
    region.paddedDepth = 60;
    region.columns.resize(60 * 60);
    terrain.computePaddedRegion(region.worldOriginX, region.worldOriginZ,
                                48, 48, 6, region.columns.data());
    for (int lz = 0; lz < 60; ++lz) {
        for (int lx = 0; lx < 60; ++lx) {
            int wx = region.worldOriginX + lx - 6;
            int wz = region.worldOriginZ + lz - 6;
            SurfaceColumn direct = terrain.sampleColumn(wx, wz);
            const auto& cached = region.col(lx, lz);
            require(cached.height == direct.height &&
                    cached.biome == direct.biome &&
                    cached.isRiver == direct.river &&
                    cached.waterLevel == direct.waterLevel &&
                    cached.localRelief == direct.localRelief &&
                    cached.archetype == direct.archetype &&
                    cached.secondaryArchetype == direct.secondaryArchetype &&
                    std::abs(cached.archetypeBlend - direct.archetypeBlend) < 0.00001f &&
                    std::abs(cached.densityWeight - direct.densityWeight) < 0.00001f &&
                    std::abs(cached.primaryArchetypeWeight -
                             direct.primaryArchetypeWeight) < 0.00001f &&
                    std::abs(cached.volcanicWeight - direct.volcanicWeight) < 0.00001f &&
                    std::abs(cached.craterWeight - direct.craterWeight) < 0.00001f &&
                    cached.basin.upstreamSize == direct.basin.upstreamSize &&
                    std::abs(cached.basin.channelWidth -
                             direct.basin.channelWidth) < 0.00001f &&
                    cached.basin.channelWaterY == direct.basin.channelWaterY &&
                    cached.basin.channelBedY == direct.basin.channelBedY &&
                    std::abs(cached.basin.valleyWidth -
                             direct.basin.valleyWidth) < 0.00001f &&
                    cached.densityMinY == direct.densityMinY &&
                    cached.densityMaxY == direct.densityMaxY,
                    "region cache disagrees with world-coordinate sample");
        }
    }

    // Tree anchors are independent of whether an area is requested as one
    // region or as four singleton chunks.
    constexpr int originX = -16;
    constexpr int originZ = -16;
    constexpr int area = 32;
    std::vector<int> heights(area * area);
    std::vector<Biome> biomes(area * area);
    std::vector<uint8_t> rivers(area * area);
    for (int z = 0; z < area; ++z) {
        for (int x = 0; x < area; ++x) {
            auto col = terrain.sampleColumn(originX + x, originZ + z);
            size_t i = static_cast<size_t>(z) * area + x;
            heights[i] = col.height;
            biomes[i] = col.biome;
            rivers[i] = col.river ? 1 : 0;
        }
    }

    TreeGenerator trees(seed);
    std::vector<RegionGenerationData::TreePlacement> regionTrees;
    trees.generateTreesRegion(originX, originZ, area, area, heights.data(),
                              biomes.data(), rivers.data(), 0, regionTrees);
    std::set<TreeKey> regionSet;
    for (const auto& tree : regionTrees) {
        regionSet.emplace(originX + tree.localX, originZ + tree.localZ,
                          tree.baseY, tree.trunkHeight,
                          static_cast<int>(tree.type));
    }

    std::set<TreeKey> chunkSet;
    for (int cz = 0; cz < 2; ++cz) {
        for (int cx = 0; cx < 2; ++cx) {
            int h[16][16]{};
            Biome b[16][16]{};
            bool r[16][16]{};
            for (int z = 0; z < 16; ++z) {
                for (int x = 0; x < 16; ++x) {
                    size_t i = static_cast<size_t>(cz * 16 + z) * area +
                               static_cast<size_t>(cx * 16 + x);
                    h[x][z] = heights[i];
                    b[x][z] = biomes[i];
                    r[x][z] = rivers[i] != 0;
                }
            }
            int chunkX = originX + cx * 16;
            int chunkZ = originZ + cz * 16;
            for (const auto& tree : trees.generateTrees(chunkX, chunkZ, h, b, r)) {
                chunkSet.emplace(chunkX + tree.localX, chunkZ + tree.localZ,
                                 tree.baseY, tree.trunkHeight,
                                 static_cast<int>(tree.type));
            }
        }
    }
    require(regionSet == chunkSet, "region and singleton tree anchors differ");

    // Full generation equivalence: terrain, caves, ores, decorations and trees
    // must not depend on region-vs-singleton execution.
    WorldGenerator regionWorld(seed);
    {
        std::vector<CaveColumnInfo> smallColumns(16 * 16);
        std::vector<CaveColumnInfo> largeColumns(48 * 48);
        for (int z = 0; z < 48; ++z) for (int x = 0; x < 48; ++x) {
            const auto column = regionWorld.getHeightPipeline().sampleColumn(x, z);
            const CaveColumnInfo info{column.height, column.waterLevel,
                column.river || column.height < column.waterLevel};
            largeColumns[static_cast<size_t>(z) * 48 + x] = info;
            if (x < 16 && z < 16) smallColumns[static_cast<size_t>(z) * 16 + x] = info;
        }
        const auto smallCaves = regionWorld.getCaveGenerator().generateVolume(0,0,16,16,smallColumns);
        const auto largeCaves = regionWorld.getCaveGenerator().generateVolume(0,0,48,48,largeColumns);
        for (int z=0;z<16;++z) for(int x=0;x<16;++x)
            for(int y=Config::WORLD_MIN_Y;y<Config::WORLD_MAX_Y;++y)
                require(smallCaves.get(x,y,z)==largeCaves.get(x,y,z),
                        "cave request size changes overlapping output");
    }
    // Full generation equivalence: terrain, caves, ores, decorations, trees
    // and structures must not depend on region-vs-singleton execution.
    auto verifyFullEquivalence = [&](uint64_t equivalenceSeed, int originCX,
                                     int originCZ) {
        WorldGenerator regionWorld(equivalenceSeed);
        RegionGenerator regionGenerator(
            regionWorld.getHeightPipeline(), regionWorld.getCaveGenerator(),
            regionWorld.getTreeGenerator(), regionWorld.getOreGenerator(),
            equivalenceSeed);
        std::vector<std::unique_ptr<Chunk>> regionOwned;
        std::vector<Chunk*> regionChunks;
        for (int cz = 0; cz < 3; ++cz) {
            for (int cx = 0; cx < 3; ++cx) {
                regionOwned.push_back(std::make_unique<Chunk>(
                    originCX + cx, originCZ + cz));
                regionChunks.push_back(regionOwned.back().get());
            }
        }
        std::vector<RegionGenerationData::PendingBlock> regionPending;
        regionGenerator.generateRegion(originCX, originCZ, 3,
                                       Config::REGION_PADDING, regionChunks,
                                       regionPending);
        std::vector<CaveColumnInfo> caveColumns(48 * 48);
        const int caveOriginX = originCX * Config::CHUNK_SIZE_X;
        const int caveOriginZ = originCZ * Config::CHUNK_SIZE_Z;
        for (int z = 0; z < 48; ++z) {
            for (int x = 0; x < 48; ++x) {
                const SurfaceColumn column =
                    regionWorld.sampleTerrainColumn(caveOriginX + x,
                                                    caveOriginZ + z);
                caveColumns[static_cast<size_t>(z) * 48 + x] = {
                    column.height, column.waterLevel,
                    column.river || column.height < column.waterLevel};
            }
        }
        const CaveVolume unmodifiedCaves =
            regionWorld.getCaveGenerator().generateVolume(
                caveOriginX, caveOriginZ, 48, 48, caveColumns);

        WorldGenerator singletonWorld(equivalenceSeed);
        std::vector<std::unique_ptr<Chunk>> singletonOwned;
        std::vector<RegionGenerationData::PendingBlock> singletonPending;
        for (int cz = 0; cz < 3; ++cz) {
            for (int cx = 0; cx < 3; ++cx) {
                singletonOwned.push_back(std::make_unique<Chunk>(
                    originCX + cx, originCZ + cz));
                Chunk& chunk = *singletonOwned.back();
                singletonWorld.generate(chunk, {}, [&](int wx, int wy, int wz,
                                                       BlockId id) {
                    singletonPending.push_back({wx, wy, wz, id});
                }, [&](int wx, int wy, int wz, BlockId id,
                       StructureLootProfile, uint64_t) {
                    singletonPending.push_back({wx, wy, wz, id, true});
                });
            }
        }
        // Apply pending blocks with the streamer's two-pass semantics:
        // leaf decorations first, then unconditional structure overwrites.
        const auto floorChunk = [](int value) {
            const int quotient = value / Config::CHUNK_SIZE_X;
            return value % Config::CHUNK_SIZE_X < 0 ? quotient - 1 : quotient;
        };
        for (int pass = 0; pass < 2; ++pass) {
            for (const auto& block : singletonPending) {
                if ((pass == 0) == block.overwrite) continue;
                const int cx = floorChunk(block.worldX) - originCX;
                const int cz = floorChunk(block.worldZ) - originCZ;
                if (cx < 0 || cx >= 3 || cz < 0 || cz >= 3) continue;
                Chunk& chunk = *singletonOwned[static_cast<size_t>(cz) * 3 + cx];
                const int lx = block.worldX - chunk.worldX();
                const int lz = block.worldZ - chunk.worldZ();
                if (!block.overwrite) {
                    const BlockId current = chunk.getBlock(lx, block.worldY, lz);
                    const bool leaf = current == BlockId::LEAVES ||
                                current == BlockId::BIRCH_LEAVES ||
                                current == BlockId::SPRUCE_LEAVES ||
                                current == BlockId::JUNGLE_LEAVES ||
                                current == BlockId::ACACIA_LEAVES;
                    if (current != BlockId::AIR && current != BlockId::SNOW &&
                        !leaf)
                        continue;
                }
                chunk.setBlock(lx, block.worldY, lz, block.id);
            }
        }
        size_t caveDecorationCount = 0;
        size_t preservedOreCount = 0;
        for (size_t i = 0; i < regionChunks.size(); ++i) {
            for (int y = Config::WORLD_MIN_Y; y < Config::WORLD_MAX_Y; ++y) {
                for (int z = 0; z < 16; ++z) {
                    for (int x = 0; x < 16; ++x) {
                        const BlockId block = regionChunks[i]->getBlock(x, y, z);
                        if (block !=
                            singletonOwned[i]->getBlock(x, y, z)) {
                            std::cerr << "mismatch seed=" << equivalenceSeed
                                      << " chunk=" << i << " x=" << x
                                      << " y=" << y << " z=" << z
                                      << " region=" << static_cast<int>(regionChunks[i]->getBlock(x,y,z))
                                      << " singleton=" << static_cast<int>(singletonOwned[i]->getBlock(x,y,z))
                                      << '\n';
                            require(false, "region and singleton full block output differ");
                        }
                        const uint16_t raw = static_cast<uint16_t>(block);
                        if (raw >= static_cast<uint16_t>(BlockId::DRIPSTONE_BLOCK) &&
                            raw <= static_cast<uint16_t>(BlockId::SULFUR_CRUST)) {
                            ++caveDecorationCount;
                            require(y > Config::WORLD_MIN_Y,
                                    "cave decoration overwrote the bedrock floor");
                        }
                        if (block == BlockId::COAL_ORE ||
                            block == BlockId::IRON_ORE ||
                            block == BlockId::GOLD_ORE ||
                            block == BlockId::DIAMOND_ORE ||
                            block == BlockId::EMERALD_ORE ||
                            block == BlockId::DEEPSLATE_EMERALD_ORE)
                            ++preservedOreCount;
                        const bool caveFeature =
                            block == BlockId::POINTED_DRIPSTONE_UP ||
                            block == BlockId::POINTED_DRIPSTONE_DOWN ||
                            block == BlockId::HANGING_ROOTS ||
                            block == BlockId::GLOW_FERN ||
                            block == BlockId::RESONANT_CRYSTAL ||
                            isCrystalCluster(block) || block == BlockId::CAVE_GLOWSHROOM;
                        if (!caveFeature) continue;
                        const int wx = regionChunks[i]->worldX() + x;
                        const int wz = regionChunks[i]->worldZ() + z;
                        require(unmodifiedCaves.get(wx, y, wz) == CaveCell::Air,
                                "cave feature replaced an aquifer or lava cell");
                        if (block == BlockId::POINTED_DRIPSTONE_UP ||
                            block == BlockId::GLOW_FERN ||
                            block == BlockId::RESONANT_CRYSTAL || isCrystalCluster(block) ||
                            block == BlockId::CAVE_GLOWSHROOM)
                            require(isSolid(regionChunks[i]->getBlock(x, y - 1, z)),
                                    "floor cave feature lacks solid support");
                        if (block == BlockId::POINTED_DRIPSTONE_DOWN ||
                            block == BlockId::HANGING_ROOTS)
                            require(isSolid(regionChunks[i]->getBlock(x, y + 1, z)),
                                    "ceiling cave feature lacks solid support");
                    }
                }
            }
        }
        require(caveDecorationCount > 0,
                "full generation sample contained no v14 cave decoration");
        require(preservedOreCount > 0,
                "cave decoration phase removed every ore from the sample");
    };
    verifyFullEquivalence(seed, 0, 0);

    // Pick a seed whose structure anchor sits inside the (-1,-1) region core
    // while its footprint crosses the region boundary, then verify full
    // equivalence there: negative coordinates and cross-region pending
    // overwrites are both exercised.
    constexpr int forcedOriginCX = -1;
    constexpr int forcedOriginCZ = -1;
    constexpr int forcedWorldOrigin = forcedOriginCX * Config::CHUNK_SIZE_X;
    constexpr int forcedCoreEnd = forcedWorldOrigin + 48;
    uint64_t forcedStructureSeed = 0;
    bool foundCrossingStructure = false;
    for (uint64_t candidate = 1; candidate < 512 && !foundCrossingStructure;
         ++candidate) {
        WorldGenerator probeWorld(candidate);
        std::vector<StructurePlacement> probeStructures;
        probeWorld.getStructureGenerator().generateStructuresRegion(
            forcedWorldOrigin, forcedWorldOrigin, 48, 48, probeStructures);
        for (const StructurePlacement& placement : probeStructures) {
            if (placement.minX < forcedWorldOrigin ||
                placement.maxX >= forcedCoreEnd ||
                placement.minZ < forcedWorldOrigin ||
                placement.maxZ >= forcedCoreEnd) {
                forcedStructureSeed = candidate;
                foundCrossingStructure = true;
                break;
            }
        }
    }
    require(foundCrossingStructure,
            "no candidate seed placed a cross-boundary structure");
    verifyFullEquivalence(forcedStructureSeed, forcedOriginCX, forcedOriginCZ);

    // Superflat generation is a fixed world-coordinate preset and must use
    // the same four layers through both the region and singleton paths.
    WorldGenerator flatRegionWorld(1234, WorldType::Superflat);
    WorldGenerator flatOtherSeed(9876, WorldType::Superflat);
    const int flatSurface = Config::WORLD_MIN_Y + 3;
    require(flatRegionWorld.getTerrainHeight(-37, 91) == flatSurface &&
            flatRegionWorld.queryHeightBiome(-37, 91).height == flatSurface &&
            flatRegionWorld.queryHeightBiome(-37, 91).biome == Biome::PLAINS,
            "superflat height and biome queries are fixed");
    require(flatRegionWorld.sampleTerrainColumn(-37, 91).waterLevel ==
                Config::WORLD_MIN_Y - 1 &&
            !flatRegionWorld.sampleTerrainColumn(-37, 91).river,
            "superflat columns have no water or river");

    std::vector<std::unique_ptr<Chunk>> flatRegionOwned;
    std::vector<Chunk*> flatRegionChunks;
    for (int cz = 0; cz < 3; ++cz) {
        for (int cx = 0; cx < 3; ++cx) {
            flatRegionOwned.push_back(std::make_unique<Chunk>(cx - 1, cz - 1));
            flatRegionChunks.push_back(flatRegionOwned.back().get());
        }
    }
    std::vector<RegionGenerationData::PendingBlock> flatPending;
    flatRegionWorld.generateRegion(-1, -1, 3, Config::REGION_PADDING,
                                   flatRegionChunks, flatPending);
    require(flatPending.empty(), "superflat region has no cross-chunk placements");
    for (const Chunk* chunk : flatRegionChunks) {
        require(chunk->generated.load(), "superflat region marks chunks generated");
        for (int z = 0; z < Config::CHUNK_SIZE_Z; ++z) {
            for (int x = 0; x < Config::CHUNK_SIZE_X; ++x) {
                require(chunk->getColumnMaxY(x, z) == flatSurface,
                        "superflat column max is the grass layer");
                for (int y = Config::WORLD_MIN_Y; y < Config::WORLD_MAX_Y; ++y) {
                    const BlockId expected = y == Config::WORLD_MIN_Y
                        ? BlockId::BEDROCK
                        : y <= Config::WORLD_MIN_Y + 2 ? BlockId::DIRT
                        : y == flatSurface ? BlockId::GRASS : BlockId::AIR;
                    require(chunk->getBlock(x, y, z) == expected,
                            "superflat region contains an unexpected block");
                }
            }
        }
    }

    auto flatSingleton = std::make_unique<Chunk>(-1, -1);
    flatOtherSeed.generate(*flatSingleton);
    for (int y = Config::WORLD_MIN_Y; y < Config::WORLD_MAX_Y; ++y)
        require(flatSingleton->getBlock(3, y, 11) ==
                    flatRegionChunks.front()->getBlock(3, y, 11),
                "superflat singleton differs from region output");

    std::cout << "biomes=" << observedBiomes.size()
              << "/" << allBiomes.size()
              << " archetypes=" << observedArchetypes.size()
              << "/" << allArchetypes.size()
              << " rivers=" << riverColumns
              << " swamp=" << biomeCounts[static_cast<size_t>(Biome::SWAMP)]
              << " jungle=" << biomeCounts[static_cast<size_t>(Biome::JUNGLE)]
              << " badlands=" << biomeCounts[static_cast<size_t>(Biome::BADLANDS)]
              << " trees=" << regionSet.size() << '\n';
}

void testOverworldStructures() {
    constexpr uint64_t seed = 1234567890ULL;
    Noise legacy(seed);
    HeightPipeline terrain(legacy, seed);
    // ── Structure placement ─────────────────────────────────────────────
    // Anchors, footprints, and layout variants are pure world-coordinate
    // functions. Two generators with the same seed produce identical
    // placements, a different seed changes the window, and the region window
    // query agrees with per-chunk queries over the same area.
    StructureGenerator structureGenerator(seed, terrain);
    StructureGenerator structureRepeat(seed, terrain);
    std::vector<StructurePlacement> structureWindow;
    std::vector<StructurePlacement> structureWindowRepeat;
    structureGenerator.generateStructuresRegion(-512, -512, 1024, 1024,
                                                structureWindow);
    structureRepeat.generateStructuresRegion(-512, -512, 1024, 1024,
                                             structureWindowRepeat);
    require(structureWindow.size() == structureWindowRepeat.size(),
            "same-seed structure placement changed between runs");
    for (size_t i = 0; i < structureWindow.size(); ++i) {
        const StructurePlacement& a = structureWindow[i];
        const StructurePlacement& b = structureWindowRepeat[i];
        require(a.localX == b.localX && a.localZ == b.localZ &&
                    a.baseY == b.baseY && a.type == b.type &&
                    a.variant == b.variant && a.minX == b.minX &&
                    a.maxX == b.maxX && a.minZ == b.minZ && a.maxZ == b.maxZ,
                "same-seed structure placement fields differ");
    }

    constexpr uint64_t structureOtherSeed = 987654321ULL;
    Noise structureOtherLegacy(structureOtherSeed);
    HeightPipeline structureOtherTerrain(structureOtherLegacy, structureOtherSeed);
    StructureGenerator structureOther(structureOtherSeed, structureOtherTerrain);
    std::vector<StructurePlacement> structureOtherWindow;
    structureOther.generateStructuresRegion(-512, -512, 1024, 1024,
                                            structureOtherWindow);
    bool structureSeedsDiffer = structureWindow.size() != structureOtherWindow.size();
    if (!structureSeedsDiffer) {
        for (size_t i = 0; i < structureWindow.size(); ++i) {
            const StructurePlacement& a = structureWindow[i];
            const StructurePlacement& b = structureOtherWindow[i];
            if (a.localX != b.localX || a.localZ != b.localZ ||
                a.type != b.type) {
                structureSeedsDiffer = true;
                break;
            }
        }
    }
    require(structureSeedsDiffer,
            "different seeds produced identical structure placement");

    // Region-window and per-chunk placement queries agree over a shared area.
    std::set<std::tuple<int, int, int>> structureRegionSet;
    for (const StructurePlacement& placement : structureWindow) {
        structureRegionSet.emplace(-512 + placement.localX,
                                   -512 + placement.localZ,
                                   static_cast<int>(placement.type));
    }
    std::set<std::tuple<int, int, int>> structureChunkSet;
    for (int cz = -32; cz < 32; ++cz) {
        for (int cx = -32; cx < 32; ++cx) {
            for (const StructurePlacement& placement :
                 structureGenerator.generateStructures(cx * 16, cz * 16)) {
                structureChunkSet.emplace(cx * 16 + placement.localX,
                                          cz * 16 + placement.localZ,
                                          static_cast<int>(placement.type));
            }
        }
    }
    require(structureRegionSet == structureChunkSet,
            "region and chunk structure placement queries differ");

    // A fixed exploration window exposes every structure type, and biome
    // gates hold at each accepted anchor.
    std::array<size_t, static_cast<size_t>(StructureType::Count)> structureCounts{};
    std::vector<StructurePlacement> explorationStructures;
    structureGenerator.generateStructuresRegion(-8192, -8192, 16384, 16384,
                                                explorationStructures);
    // Population queries must preserve every accepted village anchor even
    // when its terrain or spacing depends on cells outside the query window.
    for (const auto& placement : explorationStructures) {
        if (!isVillageStructure(placement.type)) continue;
        std::vector<StructurePlacement> villages;
        structureGenerator.generateStructuresRegion(
            -8192 + placement.localX, -8192 + placement.localZ, 1, 1, villages,
            StructureGenerator::Selection::Villages);
        require(villages.size() == 1 && villages.front().type == placement.type &&
                    villages.front().variant == placement.variant &&
                    villages.front().baseY == placement.baseY,
                "village population query disagrees with regional generation");
    }
    bool seedDiffersStructures = false;
    for (const StructurePlacement& placement : explorationStructures) {
        ++structureCounts[static_cast<size_t>(placement.type)];
        const int worldX = -8192 + placement.localX;
        const int worldZ = -8192 + placement.localZ;
        const HeightBiome anchorBiome = terrain.queryHeightBiome(worldX, worldZ);
        switch (placement.type) {
            case StructureType::DesertWell:
            case StructureType::DesertVillage:
            case StructureType::DesertTemple:
                require(anchorBiome.biome == Biome::DESERT,
                        "desert structure anchored outside a desert");
                break;
            case StructureType::Igloo:
                require(anchorBiome.biome == Biome::SNOW_TUNDRA,
                        "igloo anchored outside snowy plains");
                break;
            case StructureType::TaigaVillage:
                require(anchorBiome.biome==Biome::TAIGA,"taiga village biome gate failed");break;
            case StructureType::SnowVillage:
                require(anchorBiome.biome==Biome::SNOW_TUNDRA,"snow village biome gate failed");break;
            case StructureType::SavannaVillage:
                require(anchorBiome.biome==Biome::SAVANNA,"savanna village biome gate failed");break;
            case StructureType::Village:
                require(anchorBiome.biome == Biome::PLAINS ||
                            anchorBiome.biome == Biome::SUNFLOWER_PLAINS ||
                            anchorBiome.biome == Biome::MEADOW,
                        "plains village anchored outside plains family");
                break;
            case StructureType::JungleRuins:
                require(anchorBiome.biome == Biome::JUNGLE || anchorBiome.biome == Biome::KARST_FOREST,
                        "jungle ruins anchored outside a jungle family");
                break;
            case StructureType::SwampHut:
                require(anchorBiome.biome == Biome::SWAMP, "swamp hut anchored outside swamp");
                break;
            case StructureType::MountainWatchtower:
                require(anchorBiome.biome == Biome::MOUNTAINS || anchorBiome.biome == Biome::HILLS ||
                            anchorBiome.biome == Biome::ROCKY_STEPPE || anchorBiome.biome == Biome::LIMESTONE_HIGHLANDS,
                        "watchtower anchored outside its mountain families");
                break;
            case StructureType::StoneCircle:
                require(anchorBiome.biome == Biome::MEADOW || anchorBiome.biome == Biome::ALPINE_TUNDRA ||
                            anchorBiome.biome == Biome::ROCKY_STEPPE, "stone circle anchored outside upland biomes");
                break;
            case StructureType::AbandonedFarmstead:
                require(anchorBiome.biome == Biome::PLAINS || anchorBiome.biome == Biome::SUNFLOWER_PLAINS ||
                            anchorBiome.biome == Biome::SAVANNA || anchorBiome.biome == Biome::DRY_WOODLAND,
                        "farmstead anchored outside its plains families");
                break;
            default:
                break;
        }
    }
    std::vector<StructurePlacement> explorationOther;
    structureOther.generateStructuresRegion(-8192, -8192, 16384, 16384,
                                            explorationOther);
    if (explorationStructures.size() == explorationOther.size()) {
        for (size_t i = 0; i < explorationStructures.size(); ++i) {
            if (explorationStructures[i].type != explorationOther[i].type ||
                explorationStructures[i].localX != explorationOther[i].localX ||
                explorationStructures[i].localZ != explorationOther[i].localZ) {
                seedDiffersStructures = true;
                break;
            }
        }
    } else {
        seedDiffersStructures = true;
    }
    require(seedDiffersStructures,
            "different seeds produced identical structure exploration windows");
    // Generation v12 raises real accepted village density, not merely the
    // number of pre-biome candidates. The same v11 seed/window produced 12
    // plains villages and 2 desert villages.
    std::cout << "structure window counts: village="
              << structureCounts[static_cast<size_t>(StructureType::Village)]
              << " desert_village="
              << structureCounts[static_cast<size_t>(StructureType::DesertVillage)]
              << " hut="
              << structureCounts[static_cast<size_t>(StructureType::TravelerHut)]
              << " camp="
              << structureCounts[static_cast<size_t>(StructureType::AbandonedCamp)]
              << " well="
              << structureCounts[static_cast<size_t>(StructureType::DesertWell)]
              << " igloo="
              << structureCounts[static_cast<size_t>(StructureType::Igloo)]
              << " tower="
              << structureCounts[static_cast<size_t>(StructureType::RuinedTower)]
              << " lumber="
              << structureCounts[static_cast<size_t>(StructureType::LumberCamp)]
              << '\n';
    require(structureCounts[static_cast<size_t>(StructureType::Village)] >= 36 &&
                structureCounts[static_cast<size_t>(
                    StructureType::DesertVillage)] >= 4,
            "v12 village density fell back to the sparse v11 baseline");
    for (const StructureType type : OVERWORLD_STRUCTURE_TYPES)
        require(structureCounts[static_cast<size_t>(type)] > 0,
                "structure type is missing from the exploration window");
    for (const auto& fixture : NEW_STRUCTURE_FIXTURES)
        std::cout << structureCommandName(fixture.type) << " window count="
                  << structureCounts[static_cast<size_t>(fixture.type)] << '\n';

    // Locate uses the same accepted anchors and must return the globally
    // nearest one in the search radius, not merely the first cell-ring hit.
    for (const StructureType type : OVERWORLD_STRUCTURE_TYPES) {
        const StructurePlacement* expected = nullptr;
        int64_t expectedDistanceSquared = std::numeric_limits<int64_t>::max();
        for (const StructurePlacement& placement : explorationStructures) {
            if (placement.type != type) continue;
            const int64_t x = -8192LL + placement.localX;
            const int64_t z = -8192LL + placement.localZ;
            const int64_t distanceSquared = x * x + z * z;
            if (distanceSquared > 8192LL * 8192LL ||
                distanceSquared >= expectedDistanceSquared)
                continue;
            expectedDistanceSquared = distanceSquared;
            expected = &placement;
        }
        const auto located = structureGenerator.locateNearest(type, 0, 0);
        require(expected != nullptr && located.has_value(),
                "structure locator failed to find an explored structure type");
        require(located->worldX == -8192 + expected->localX &&
                    located->worldZ == -8192 + expected->localZ &&
                    located->baseY == expected->baseY &&
                    located->type == type,
                "structure locator disagrees with generated anchor placement");
    }

    // Structure material sanity: build a chosen placement through a
    // recording writer and confirm the signature materials appear.
    testNewStructureGeneration(terrain, structureGenerator);
    auto countMaterials = [](const StructurePlacement& placement,
                             std::set<BlockId>& blocks) {
        StructureGenerator::build(placement, [&](int, int, int, BlockId id) {
            blocks.insert(id);
        });
    };
    bool checkedVillageMaterials = false;
    bool checkedIglooMaterials = false;
    bool checkedWellMaterials = false;
    for (const StructurePlacement& placement : explorationStructures) {
        std::set<BlockId> materials;
        countMaterials(placement, materials);
        if (placement.type == StructureType::Village && !checkedVillageMaterials) {
            bool hasBed = false;
            bool hasWorkstation = false;
            for (const BlockId block : materials) {
                hasBed = hasBed || isBed(block);
                hasWorkstation = hasWorkstation || isVillagerWorkstation(block);
            }
            require(materials.count(BlockId::PLANKS) > 0 &&
                        materials.count(BlockId::COBBLESTONE) > 0 &&
                        materials.count(BlockId::WATER) > 0 &&
                        materials.count(BlockId::FARMLAND_7) > 0 &&
                        hasBed && hasWorkstation,
                    "plains village lacks signature materials");
            std::vector<std::tuple<int, int, int, BlockId>> villageWrites;
            StructureGenerator::build(
                placement, [&](int x, int y, int z, BlockId id) {
                    villageWrites.emplace_back(x, y, z, id);
                });
            for (const auto& write : villageWrites) {
                ArchitecturalBlockState state;
                if (std::get<1>(write) == placement.baseY + 1 &&
                    decodeArchitecturalBlock(std::get<3>(write), state)) {
                    require(state.shape != RenderShape::Slab,
                            "village doorway retained a body-blocking low slab");
                }
            }
            checkedVillageMaterials = true;
        }
        if (placement.type == StructureType::DesertVillage) {
            require(materials.count(BlockId::TERRACOTTA) > 0 &&
                        materials.count(BlockId::SAND) > 0,
                    "desert village lacks adobe materials");
            std::vector<std::tuple<int, int, int, BlockId>> villageWrites;
            StructureGenerator::build(
                placement, [&](int x, int y, int z, BlockId id) {
                    villageWrites.emplace_back(x, y, z, id);
                });
            for (const auto& write : villageWrites) {
                ArchitecturalBlockState state;
                if (std::get<1>(write) == placement.baseY + 1 &&
                    decodeArchitecturalBlock(std::get<3>(write), state)) {
                    require(state.shape != RenderShape::Slab,
                            "desert village doorway retained a body-blocking low slab");
                }
            }
        }
        if (placement.type == StructureType::Igloo && !checkedIglooMaterials) {
            bool hasBed = false;
            for (const BlockId block : materials) hasBed = hasBed || isBed(block);
            require(materials.count(BlockId::SNOW) > 0 &&
                        materials.count(BlockId::WHITE_WOOL) > 0 &&
                        hasBed,
                    "igloo lacks snow, wool, or bed materials");
            require(materials.count(BlockId::AIR) > 0,
                    "igloo interior is not carved out");
            // Geometry: hollow dome with a walkable interior, intact shell,
            // and an open entrance.
            const int ix = (placement.minX + placement.maxX) / 2;
            const int iz = (placement.minZ + placement.maxZ) / 2;
            const int ibase = placement.baseY;
            std::vector<std::tuple<int, int, int, BlockId>> iglooWrites;
            StructureGenerator::build(placement,
                                      [&](int x, int y, int z, BlockId id) {
                                          iglooWrites.emplace_back(x, y, z, id);
                                      });
            const auto at = [&](int x, int y, int z) {
                BlockId id = BlockId::AIR;
                for (const auto& w : iglooWrites)
                    if (std::get<0>(w) == x && std::get<1>(w) == y &&
                        std::get<2>(w) == z)
                        id = std::get<3>(w);
                return id;
            };
            require(at(ix, ibase + 1, iz) == BlockId::AIR,
                    "igloo center interior is not air");
            require(at(ix, ibase + 4, iz) == BlockId::SNOW,
                    "igloo dome cap is missing");
            int doorEntrances = 0;
            int intactWalls = 0;
            for (const auto& direction : std::array<std::pair<int, int>, 4>{
                     std::pair<int, int>{0, -3}, {3, 0}, {0, 3}, {-3, 0}}) {
                const BlockId wall = at(ix + direction.first, ibase + 1,
                                        iz + direction.second);
                DoorState door,upper;
                if(decodeDoor(wall,door)) {
                    require(!door.upper && !door.open && door.material==DoorMaterial::Spruce &&
                        decodeDoor(at(ix+direction.first,ibase+2,iz+direction.second),upper) &&
                        upper.upper && upper.material==door.material && upper.direction==door.direction,
                        "rotated igloo door pair or material mismatch");
                    const auto outward=bedDirectionOffset(door.direction);
                    require(outward.x*3==direction.first && outward.z*3==direction.second,
                        "rotated igloo door does not face its entrance");
                    ++doorEntrances;
                }
                intactWalls += wall == BlockId::SNOW ? 1 : 0;
            }
            require(doorEntrances == 1 && intactWalls >= 1,
                    "rotated igloo lacks its door entrance or intact outer wall");
            checkedIglooMaterials = true;
        }
        if (placement.type == StructureType::DesertWell && !checkedWellMaterials) {
            require(materials.count(BlockId::TERRACOTTA) > 0 &&
                        materials.count(BlockId::WATER) > 0,
                    "desert well lacks terracotta or water");
            checkedWellMaterials = true;
        }
    }
    require(checkedVillageMaterials && checkedIglooMaterials &&
                checkedWellMaterials,
            "exploration window did not expose village, igloo, or well");

    // Enclosed overworld blueprints must keep their wall/roof envelopes
    // intact.  Record the last write at each coordinate because AIR carving
    // and later furnishings intentionally overwrite earlier shell blocks.
    const auto finalBlueprint = [](StructureType type, int radius,
                                   uint64_t variant = 0) {
        StructurePlacement placement;
        placement.type = type;
        placement.baseY = 100;
        placement.variant = variant;
        placement.minX = -radius;
        placement.maxX = radius;
        placement.minZ = -radius;
        placement.maxZ = radius;
        std::map<std::tuple<int, int, int>, BlockId> blocks;
        StructureGenerator::build(
            placement, [&](int x, int y, int z, BlockId id) {
                blocks[{x, y, z}] = id;
            });
        return blocks;
    };
    const auto finalBlock = [](const auto& blocks, int x, int y, int z) {
        const auto it = blocks.find({x, y, z});
        return it == blocks.end() ? BlockId::AIR : it->second;
    };
    {
        const auto village = finalBlueprint(StructureType::Village, 48);
        const auto house=VillageLayout::create(StructurePlacement{0,0,100,StructureType::Village,0,-48,48,-48,48}).buildings.front();
        require(finalBlock(village, house.x, 105, house.z) == BlockId::PLANKS,
                "plains village house has an open wall-to-roof course");
    }
    {
        const auto hut = finalBlueprint(StructureType::TravelerHut, 5);
        require(finalBlock(hut, 0, 104, 0) == BlockId::PLANKS,
                "traveler hut has an open wall-to-roof course");
        require(finalBlock(hut, -3, 101, 2) == BlockId::PLANKS,
                "traveler hut decoration replaced a wall block");
    }
    {
        const auto igloo = finalBlueprint(StructureType::Igloo, 7);
        for (const auto& diagonal : std::array<std::pair<int, int>, 4>{{
                 {-2, -2}, {2, -2}, {2, 2}, {-2, 2}}}) {
            require(finalBlock(igloo, diagonal.first, 101,
                               diagonal.second) == BlockId::SNOW,
                    "igloo diagonal shell has a lower-wall hole");
        }
    }

    // Every public blueprint honors its advertised horizontal reservation,
    // remains inside the world build range, and derives visible variation only
    // from the stable placement variant.
    const std::array<int, 21> blueprintRadii{
        80, 80, 5, 6, 4, 7, 5, 8, 9, 5, 6, 3, 10, 8, 6, 6, 7, 10, 80, 80, 80};
    for (size_t typeIndex = 0; typeIndex < STRUCTURE_TYPES.size(); ++typeIndex) {
        const StructureType type = STRUCTURE_TYPES[typeIndex];
        auto makePlacement = [&](uint64_t variant) {
            StructurePlacement placement;
            placement.type = type;
            placement.baseY = 100;
            placement.variant = variant;
            const int radius = blueprintRadii[typeIndex];
            placement.minX = -radius;
            placement.maxX = radius;
            placement.minZ = -radius;
            placement.maxZ = radius;
            return placement;
        };
        using StructureWrite = std::tuple<int, int, int, BlockId>;
        std::vector<StructureWrite> firstWrites;
        std::vector<StructureWrite> secondWrites;
        const StructurePlacement first = makePlacement(0x1020304050607080ULL);
        const StructurePlacement second = makePlacement(0xfedcba9876543210ULL);
        StructureGenerator::build(first, [&](int x, int y, int z, BlockId id) {
            require(x >= first.minX && x <= first.maxX &&
                        z >= first.minZ && z <= first.maxZ,
                    "structure blueprint wrote beyond its reserved footprint");
            require(Config::isValidWorldY(y),
                    "structure blueprint wrote beyond the world build range");
            firstWrites.emplace_back(x, y, z, id);
        });
        StructureGenerator::build(second, [&](int x, int y, int z, BlockId id) {
            require(x >= second.minX && x <= second.maxX &&
                        z >= second.minZ && z <= second.maxZ,
                    "variant blueprint wrote beyond its reserved footprint");
            require(Config::isValidWorldY(y),
                    "variant blueprint wrote beyond the world build range");
            secondWrites.emplace_back(x, y, z, id);
        });
        require(!firstWrites.empty() && firstWrites != secondWrites,
                "structure variants did not produce distinct deterministic blueprints");
    }

    // Structure Chest/Furnace blocks must ride the pending channel as
    // entity-registration requests so streamed work blocks stay interactive.
    {
        StructurePlacement village{};
        bool foundVillage = false;
        for (const StructurePlacement& placement : explorationStructures) {
            if (placement.type == StructureType::Village) {
                village = placement;
                foundVillage = true;
                break;
            }
        }
        require(foundVillage,
                "no village available for entity-registration check");
        const auto floorChunk = [](int value) {
            const int quotient = value / Config::CHUNK_SIZE_X;
            return value % Config::CHUNK_SIZE_X < 0 ? quotient - 1 : quotient;
        };
        WorldGenerator entityWorld(seed);
        std::vector<WorldGenerator::VillageSpawnRequest> spawnRequests;
        WorldGenerator repeatEntityWorld(seed);
        for (int cz = floorChunk(village.minZ); cz <= floorChunk(village.maxZ); ++cz) {
            for (int cx = floorChunk(village.minX); cx <= floorChunk(village.maxX); ++cx) {
                const auto first = entityWorld.villageSpawnsForChunk(cx, cz);
                const auto repeat = repeatEntityWorld.villageSpawnsForChunk(cx, cz);
                require(first.size() == repeat.size(),
                        "village population request count changed for equal seed");
                for (size_t i = 0; i < first.size(); ++i)
                    require(first[i].position == repeat[i].position &&
                                first[i].seed == repeat[i].seed,
                            "village population request changed for equal seed");
                spawnRequests.insert(spawnRequests.end(), first.begin(), first.end());
            }
        }
        require(spawnRequests.size()==static_cast<size_t>(VillageLayout::create(village).population),
                "generated population disagrees with the village tier");
        const int anchorX = -8192 + village.localX;
        const int anchorZ = -8192 + village.localZ;
        const int originCX = floorChunk(anchorX - 24);
        const int originCZ = floorChunk(anchorZ - 24);
        std::vector<std::unique_ptr<Chunk>> entityOwned;
        std::vector<Chunk*> entityChunks;
        for (int cz = 0; cz < 3; ++cz) {
            for (int cx = 0; cx < 3; ++cx) {
                entityOwned.push_back(std::make_unique<Chunk>(
                    originCX + cx, originCZ + cz));
                entityChunks.push_back(entityOwned.back().get());
            }
        }
        std::vector<RegionGenerationData::PendingBlock> entityPending;
        entityWorld.generateRegion(originCX, originCZ, 3,
                                   Config::REGION_PADDING, entityChunks,
                                   entityPending);
        size_t workBlockRequests = 0;
        for (const RegionGenerationData::PendingBlock& pending : entityPending) {
            if ((pending.id == BlockId::CHEST ||
                 pending.id == BlockId::FURNACE) &&
                pending.overwrite && pending.needsBlockEntity)
                ++workBlockRequests;
        }
        require(workBlockRequests > 0,
                "structure work blocks did not request block-entity registration");
    }

}

void testOverworldOres() {
    constexpr uint64_t seed = 1234567890ULL;
    // Ore remains a sparse replacement of the host rock. This guards against
    // threshold regressions that turn most underground stone into ore.
    std::array<size_t, 4> oreCounts{};
    size_t sampledHostBlocks = 0;
    WorldGenerator oreWorld(seed);
    OreGenerator& ores = oreWorld.getOreGenerator();
    for (int z = -64; z < 64; ++z) {
        for (int x = -64; x < 64; ++x) {
            for (int y = 4; y < 122; ++y) {
                ++sampledHostBlocks;
                const BlockId ore = ores.getOre(
                    static_cast<float>(x) + 0.5f,
                    static_cast<float>(y) + 0.5f,
                    static_cast<float>(z) + 0.5f, BlockId::STONE);
                switch (ore) {
                    case BlockId::COAL_ORE: ++oreCounts[0]; break;
                    case BlockId::IRON_ORE: ++oreCounts[1]; break;
                    case BlockId::GOLD_ORE: ++oreCounts[2]; break;
                    case BlockId::DIAMOND_ORE: ++oreCounts[3]; break;
                    default: break;
                }
            }
        }
    }
    const size_t totalOres =
        oreCounts[0] + oreCounts[1] + oreCounts[2] + oreCounts[3];
    std::cout << "ore sample coal=" << oreCounts[0]
              << " iron=" << oreCounts[1]
              << " gold=" << oreCounts[2]
              << " diamond=" << oreCounts[3]
              << " total=" << totalOres << '/' << sampledHostBlocks << '\n';
    require(totalOres * 100 < sampledHostBlocks,
            "ore replaced at least one percent of sampled host rock");
    require(totalOres > 5781,
            "generation-v4 ore density did not exceed the v3 baseline");
    require(oreCounts[0] > 0 && oreCounts[1] > 0 &&
            oreCounts[2] > 0 && oreCounts[3] > 0,
            "sparse ore tuning removed an ore type from the sample");

    // Emeralds use the v11 coordinate-attempt distribution and are entirely
    // gated by mountain-family biomes.
    Noise sameEmeraldNoise(seed);
    OreGenerator sameEmeralds(sameEmeraldNoise, seed);
    WorldGenerator otherOreWorld(seed + 1);
    OreGenerator& otherEmeralds = otherOreWorld.getOreGenerator();
    // Four chunks meet at the origin, covering negative coordinates and both
    // sides of chunk boundaries. Full region/singleton determinism is exercised
    // separately; this case protects host variants and buried-vein exposure.
    size_t lapisCount = 0, lapisVariation = 0, buriedOnly = 0;
    bool stoneLapis = false, deepLapis = false;
    for (int z = -16; z < 16; ++z) for (int x = -16; x < 16; ++x)
        for (int y = -64; y <= 64; ++y) {
            const auto host = y < 0 ? BlockId::DEEPSLATE : BlockId::STONE;
            const auto a = ores.getOre(x+.5f,y+.5f,z+.5f,host,Biome::PLAINS,[]{return false;});
            if (a == BlockId::LAPIS_ORE || a == BlockId::DEEPSLATE_LAPIS_ORE) {
                ++lapisCount;
                stoneLapis |= a == BlockId::LAPIS_ORE;
                deepLapis |= a == BlockId::DEEPSLATE_LAPIS_ORE;
                require(a == (y < 0 ? BlockId::DEEPSLATE_LAPIS_ORE : BlockId::LAPIS_ORE),
                        "lapis did not preserve its host-rock variant");
                require(a == sameEmeralds.getOre(x+.5f,y+.5f,z+.5f,host,Biome::PLAINS,[]{return false;}),
                        "same-seed lapis vein moved");
                const auto exposed = ores.getOre(x+.5f,y+.5f,z+.5f,host,Biome::PLAINS,[]{return true;});
                buriedOnly += exposed != a;
                const auto other = otherEmeralds.getOre(x+.5f,y+.5f,z+.5f,host,Biome::PLAINS,[]{return false;});
                lapisVariation += other != a;
            }
        }
    require(lapisCount && lapisVariation && buriedOnly && stoneLapis && deepLapis,
            "lapis must have both host variants, buried-only veins and seed variation");
    size_t emeraldCount = 0;
    size_t deepEmeraldCount = 0;
    size_t differentSeedDisagreements = 0;
    for (int z = -48; z < 48; ++z) {
        for (int x = -48; x < 48; ++x) {
            // Sample the complete deepslate band and the high-density band
            // around the Y=232 triangular peak. This covers both variants
            // without turning the distribution regression into a full-volume
            // chunk-generation benchmark.
            for (int y = -16; y <= 260; ++y) {
                if (y >= 0 && y < 200) continue;
                const BlockId host = y < 0 ? BlockId::DEEPSLATE : BlockId::STONE;
                const BlockId first = ores.getOre(x + .5f, y + .5f, z + .5f,
                                                   host, Biome::MOUNTAINS);
                const BlockId repeat = sameEmeralds.getOre(
                    x + .5f, y + .5f, z + .5f, host, Biome::MOUNTAINS);
                require(first == repeat,
                        "emerald generation changed for an equal seed");
                const BlockId plains = ores.getOre(
                    x + .5f, y + .5f, z + .5f, host, Biome::PLAINS);
                require(plains != BlockId::EMERALD_ORE &&
                            plains != BlockId::DEEPSLATE_EMERALD_ORE,
                        "emerald generated outside a mountain-family biome");
                if (first == BlockId::EMERALD_ORE) ++emeraldCount;
                if (first == BlockId::DEEPSLATE_EMERALD_ORE) ++deepEmeraldCount;
                const BlockId other = otherEmeralds.getOre(
                    x + .5f, y + .5f, z + .5f, host, Biome::MOUNTAINS);
                if (first != other &&
                    (first == BlockId::EMERALD_ORE ||
                     first == BlockId::DEEPSLATE_EMERALD_ORE ||
                     other == BlockId::EMERALD_ORE ||
                     other == BlockId::DEEPSLATE_EMERALD_ORE))
                    ++differentSeedDisagreements;
            }
            require(ores.getOre(x + .5f, -16.5f, z + .5f,
                                 BlockId::DEEPSLATE, Biome::MOUNTAINS) !=
                        BlockId::DEEPSLATE_EMERALD_ORE,
                    "emerald generated below its Y=-16 lower bound");
        }
    }
    std::cout << "emerald sample normal=" << emeraldCount
              << " deep=" << deepEmeraldCount
              << " seed_disagreements=" << differentSeedDisagreements << '\n';
    require(emeraldCount > 0 && deepEmeraldCount > 0 &&
                differentSeedDisagreements > 0,
            "emerald attempts lack stone/deepslate variants or seed variation");

}

void testWorldMeshContracts() {
    // CPU mesh classification: plants and leaves use opaque/cutout geometry,
    // water uses the translucent range, and leaves carry a shader marker.
    std::vector<uint16_t> meshBlocks(Config::CHUNK_VOLUME, 0);
    auto meshIndex = [](int x, int y, int z) {
        return x + z * 16 + Config::worldYToStorageY(y) * 16 * 16;
    };
    meshBlocks[meshIndex(1, 42, 1)] = static_cast<uint16_t>(BlockId::TALL_GRASS);
    meshBlocks[meshIndex(2, 40, 2)] = static_cast<uint16_t>(BlockId::WATER);
    meshBlocks[meshIndex(3, 44, 3)] = static_cast<uint16_t>(BlockId::BIRCH_LEAVES);
    meshBlocks[meshIndex(4, 46, 4)] = static_cast<uint16_t>(BlockId::JUNGLE_LEAVES);
    int maxY[16][16]{};
    ChunkMesh mesh;
    mesh.build(0, 0, meshBlocks.data(), maxY,
               [](int, int, int) { return BlockId::AIR; },
               [](int, int, int) -> LightSample { return {}; });
    int roots=0, tips=0;
    for(const auto& v : mesh.vertices){
        if(v.face!=6.0f)continue;
        if(v.v==0.0f && v.py==42.0f)++roots;
        if(v.v==1.0f && v.py>42.8f && v.py<43.0f)++tips;
    }
    require(roots==4 && tips==4, "grass must retain its roots and bounded crossed tips");
    require(mesh.opaqueIndexCount >= 24,
            "cross-shaped vegetation was not emitted double-sided");
    require(std::any_of(mesh.vertices.begin(), mesh.vertices.end(),
                [](const MeshVertex& vertex) {
                    return vertex.face >= 16.0f && vertex.face < 22.0f;
                }),
            "leaf vertices do not carry the transparency-control marker");
    require(std::any_of(mesh.vertices.begin(), mesh.vertices.end(),
                [](const MeshVertex& vertex) {
                    return vertex.face >= 32.0f && vertex.face < 38.0f &&
                        static_cast<int>(std::floor(vertex.tile)) ==
                            getFaceTextureIndex(BlockId::JUNGLE_LEAVES,
                                                FaceDir::TOP);
                }),
            "world jungle-leaf vertices lost their forced-cutout material marker");
    require(mesh.translucentIndexCount > 0,
            "translucent blocks were not assigned a separate index range");
    require(mesh.translucentIndexOffset == mesh.opaqueIndexCount,
            "mesh layer index ranges overlap");
    require(mesh.shadowCasterIndexCount > 0,
            "terrain and foliage did not produce shadow-caster indices");
    require(mesh.shadowCasterIndexOffset ==
                mesh.translucentIndexOffset + mesh.translucentIndexCount,
            "shadow-caster range does not follow visible draw ranges");

    // Slabs and each stair orientation retain their exact half-block bounds,
    // emit no translucent geometry, and hand the same triangles to shadows.
    for (BlockHalf half : {BlockHalf::Bottom, BlockHalf::Top}) {
        for (BedDirection direction : {BedDirection::North, BedDirection::East,
                                       BedDirection::South, BedDirection::West}) {
            std::vector<uint16_t> architecturalBlocks(Config::CHUNK_VOLUME, 0);
            architecturalBlocks[meshIndex(8, 40, 8)] = static_cast<uint8_t>(
                stairBlock(ArchitecturalMaterial::Cobblestone, half, direction));
            architecturalBlocks[meshIndex(10, 40, 8)] = static_cast<uint8_t>(
                slabBlock(ArchitecturalMaterial::Terracotta, half));
            ChunkMesh architecturalMesh;
            architecturalMesh.build(0, 0, architecturalBlocks.data(), maxY,
                [&](int wx, int wy, int wz) {
                    if (wx < 0 || wx >= 16 || wz < 0 || wz >= 16 ||
                        !Config::isValidWorldY(wy)) return BlockId::AIR;
                    return static_cast<BlockId>(
                        architecturalBlocks[meshIndex(wx, wy, wz)]);
                }, [](int, int, int) -> LightSample { return {15, 0}; });
            require(architecturalMesh.opaqueIndexCount == 102 &&
                        architecturalMesh.translucentIndexCount == 0 &&
                        architecturalMesh.shadowCasterIndexCount == 102,
                    "stair/slab mesh retained an internal face or lost shadow indices");
            float minimumY = 1000.0f, maximumY = -1000.0f;
            for (const MeshVertex& vertex : architecturalMesh.vertices) {
                minimumY = std::min(minimumY, vertex.py);
                maximumY = std::max(maximumY, vertex.py);
            }
            require(std::abs(minimumY - 40.0f) < 0.0001f &&
                        std::abs(maximumY - 41.0f) < 0.0001f,
                    "architectural geometry escaped its voxel bounds");
        }
    }
    std::vector<uint16_t> joinedSlabs(Config::CHUNK_VOLUME, 0);
    joinedSlabs[meshIndex(8, 40, 8)] =
        static_cast<uint16_t>(BlockId::COBBLESTONE_SLAB_BOTTOM);
    joinedSlabs[meshIndex(9, 40, 8)] =
        static_cast<uint16_t>(BlockId::COBBLESTONE_SLAB_BOTTOM);
    ChunkMesh joinedSlabMesh;
    joinedSlabMesh.build(0, 0, joinedSlabs.data(), maxY,
        [&](int wx, int wy, int wz) {
            if (wx < 0 || wx >= 16 || wz < 0 || wz >= 16 ||
                !Config::isValidWorldY(wy)) return BlockId::AIR;
            return static_cast<BlockId>(joinedSlabs[meshIndex(wx, wy, wz)]);
        }, [](int, int, int) -> LightSample { return {15, 0}; });
    require(joinedSlabMesh.opaqueIndexCount == 60 &&
                joinedSlabMesh.shadowCasterIndexCount == 60,
            "fully covered slab boundary faces were not removed");

    std::vector<uint16_t> bedBlocks(Config::CHUNK_VOLUME, 0);
    bedBlocks[meshIndex(8, 40, 8)] = static_cast<uint16_t>(BlockId::WHITE_BED);
    bedBlocks[meshIndex(8, 40, 7)] =
        static_cast<uint16_t>(BlockId::WHITE_BED_HEAD_NORTH);
    ChunkMesh bedMesh;
    bedMesh.build(0, 0, bedBlocks.data(), maxY,
        [&](int wx, int wy, int wz) {
            if (wx < 0 || wx >= 16 || wz < 0 || wz >= 16 ||
                !Config::isValidWorldY(wy)) return BlockId::AIR;
            return static_cast<BlockId>(bedBlocks[meshIndex(wx, wy, wz)]);
        }, [](int, int, int) -> LightSample { return {15, 0}; });
    float bedMaximumY = -1000.0f;
    bool hasFrame = false, hasMattress = false, hasPillow = false;
    for (const MeshVertex& vertex : bedMesh.vertices) {
        bedMaximumY = std::max(bedMaximumY, vertex.py);
        const uint8_t tile = static_cast<uint8_t>(std::floor(vertex.tile));
        hasFrame = hasFrame || tile == getAtlasTextureIndex(BlockTexture::Planks);
        hasMattress = hasMattress || tile == getAtlasTextureIndex(BlockTexture::WhiteBedTop);
        hasPillow = hasPillow || tile == getAtlasTextureIndex(BlockTexture::WhiteWool);
    }
    require(bedMesh.vertices.size() > 200 && hasFrame && hasMattress && hasPillow,
            "bed mesh is not a composite frame, mattress, and pillow model");
    require(std::abs(bedMaximumY - (40.0f + 9.0f / 16.0f)) < 0.0001f,
            "bed mesh exceeds its nine-sixteenths maximum height");
    for (size_t index = 0; index + 2 < bedMesh.indices.size(); index += 3) {
        const MeshVertex& a = bedMesh.vertices[bedMesh.indices[index]];
        const MeshVertex& b = bedMesh.vertices[bedMesh.indices[index + 1]];
        const MeshVertex& c = bedMesh.vertices[bedMesh.indices[index + 2]];
        const glm::vec3 normal = glm::cross(
            glm::vec3(b.px-a.px,b.py-a.py,b.pz-a.pz),
            glm::vec3(c.px-a.px,c.py-a.py,c.pz-a.pz));
        require(glm::dot(normal, glm::vec3(
                    FACE_OFFSETS[static_cast<size_t>(a.face)])) < 0.0f,
                "bed cuboid face winding does not match the clockwise renderer");
    }

    std::set<std::pair<int,int>> meshNeighbors;
    for (const auto& offset : ChunkMesh::NEIGHBOR_DEPENDENCY_OFFSETS)
        meshNeighbors.emplace(offset[0], offset[1]);
    require(meshNeighbors.size() == 8 && meshNeighbors.count({-1,-1}) == 1 &&
            meshNeighbors.count({1,1}) == 1 && meshNeighbors.count({0,0}) == 0,
            "late chunk arrival does not cover all mesh dependencies");

    // Isolated surfaces receive full AO. A classic two-side corner around an
    // exposed top face must darken the shared vertex to the minimum level,
    // while a covered column is marked as having no direct sky light.
    std::vector<uint16_t> aoBlocks(Config::CHUNK_VOLUME, 0);
    aoBlocks[meshIndex(5, 40, 5)] = static_cast<uint16_t>(BlockId::STONE);
    aoBlocks[meshIndex(6, 41, 5)] = static_cast<uint16_t>(BlockId::STONE);
    aoBlocks[meshIndex(5, 41, 6)] = static_cast<uint16_t>(BlockId::STONE);
    int aoMaxY[16][16]{};
    aoMaxY[5][5] = 60;
    ChunkMesh aoMesh;
    aoMesh.build(0, 0, aoBlocks.data(), aoMaxY,
        [&](int wx, int wy, int wz) {
            if (wx < 0 || wx >= 16 || !Config::isValidWorldY(wy) ||
                wz < 0 || wz >= 16) return BlockId::AIR;
            return static_cast<BlockId>(aoBlocks[meshIndex(wx, wy, wz)]);
        }, [](int, int, int) -> LightSample { return {}; });
    bool foundDarkCorner = false;
    bool foundCoveredSurface = false;
    for (const auto& vertex : aoMesh.vertices) {
        if (vertex.face == static_cast<float>(FaceDir::TOP) &&
            std::abs(vertex.py - 41.0f) < 0.01f &&
            vertex.px >= 5.0f && vertex.px <= 6.0f &&
            vertex.pz >= 5.0f && vertex.pz <= 6.0f) {
            foundDarkCorner = foundDarkCorner || vertex.ao < 0.01f;
            foundCoveredSurface = foundCoveredSurface || vertex.skyLight < 0.01f;
        }
    }
    require(foundDarkCorner, "voxel corner AO was not generated");
    require(foundCoveredSurface, "covered surface incorrectly received sky light");

    std::vector<uint16_t> litBlocks(Config::CHUNK_VOLUME,0);
    litBlocks[meshIndex(8,40,8)]=static_cast<uint16_t>(BlockId::STONE);
    ChunkMesh litMesh;
    litMesh.build(0,0,litBlocks.data(),maxY,
        [&](int wx,int wy,int wz){
            if(wx<0||wx>=16||wz<0||wz>=16||!Config::isValidWorldY(wy))
                return BlockId::AIR;
            return static_cast<BlockId>(litBlocks[meshIndex(wx,wy,wz)]);
        },[](int wx,int,int)->LightSample{
            return {static_cast<uint8_t>(wx<9?15:7),
                    static_cast<uint8_t>(wx<9?2:14)};
        });
    float minSky=1.0f,maxSky=0.0f,minBlock=1.0f,maxBlock=0.0f;
    for(const auto& vertex:litMesh.vertices){
        if(vertex.face!=static_cast<float>(FaceDir::TOP)||
           std::abs(vertex.py-41.0f)>0.01f)continue;
        minSky=std::min(minSky,vertex.skyLight);maxSky=std::max(maxSky,vertex.skyLight);
        minBlock=std::min(minBlock,vertex.blockLight);maxBlock=std::max(maxBlock,vertex.blockLight);
    }
    require(maxSky-minSky>0.1f&&maxBlock-minBlock>0.1f,
            "smooth mesh vertices did not preserve dual-channel gradients");

    // The async worker-to-render-thread handoff must carry all layer metadata,
    // not just the vertex/index arrays. Missing counts make otherwise valid
    // chunks invisible.
    ChunkMesh activeMesh;
    activeMesh.vertices.push_back({});
    activeMesh.indices.push_back(99);
    activeMesh.indexCount = 1;
    activeMesh.opaqueIndexCount = 1;
    ChunkMesh completedMesh;
    completedMesh.vertices = mesh.vertices;
    completedMesh.indices = mesh.indices;
    completedMesh.indexCount = mesh.indexCount;
    completedMesh.opaqueIndexCount = mesh.opaqueIndexCount;
    completedMesh.translucentIndexOffset = mesh.translucentIndexOffset;
    completedMesh.translucentIndexCount = mesh.translucentIndexCount;
    activeMesh.adoptCpuGeometry(completedMesh);
    require(activeMesh.indexCount == mesh.indexCount &&
            activeMesh.opaqueIndexCount == mesh.opaqueIndexCount &&
            activeMesh.translucentIndexOffset == mesh.translucentIndexOffset &&
            activeMesh.translucentIndexCount == mesh.translucentIndexCount,
            "async mesh handoff dropped render-layer metadata");

}

void testHeaven() {
    // Heaven uses a separate deterministic island field.  Its void remains
    // air at the world bottom, columns are bounded floating islands rather
    // than a continuous plane, and region/singleton generation agree.
    WorldGenerator heaven(0x123456789ULL, WorldType::Normal,
                          DimensionId::Heaven);
    WorldGenerator heavenRepeat(0x123456789ULL, WorldType::Normal,
                                DimensionId::Heaven);
    WorldGenerator heavenDifferent(0x12345678AULL, WorldType::Normal,
                                   DimensionId::Heaven);
    constexpr std::array<glm::ivec2, 8> heavenProbes = {{
        {-768, -768}, {-257, 113}, {-1, -1}, {0, 0},
        {127, -389}, {384, 256}, {719, -64}, {768, 768}}};
    bool differentSeedChanged = false;
    for (const glm::ivec2& probe : heavenProbes) {
        const SurfaceColumn first = heaven.sampleTerrainColumn(probe.x, probe.y);
        const SurfaceColumn repeat = heavenRepeat.sampleTerrainColumn(
            probe.x, probe.y);
        require(first.height == repeat.height &&
                    first.densityMinY == repeat.densityMinY &&
                    first.densityMaxY == repeat.densityMaxY &&
                    first.biome == repeat.biome,
                "heaven generation is not deterministic for a fixed seed");
        const SurfaceColumn other = heavenDifferent.sampleTerrainColumn(
            probe.x, probe.y);
        differentSeedChanged = differentSeedChanged ||
            first.height != other.height || first.biome != other.biome ||
            first.densityMinY != other.densityMinY;
    }
    require(differentSeedChanged,
            "different Heaven seeds produced identical island samples");
    std::set<WorldGenerator::HeavenBiome> heavenBiomes;
    size_t heavenColumns = 0;
    size_t heavenAdjacentColumns = 0;
    constexpr int heavenSampleMin = -768;
    constexpr int heavenSampleMax = 768;
    constexpr int heavenSampleStep = 8;
    constexpr int heavenSampleSide =
        (heavenSampleMax - heavenSampleMin) / heavenSampleStep + 1;
    std::vector<uint8_t> heavenMask(
        static_cast<size_t>(heavenSampleSide * heavenSampleSide));
    int minimumHeavenDepth = std::numeric_limits<int>::max();
    int maximumHeavenDepth = 0;
    for (int z = -768; z <= 768; z += 8) {
        for (int x = -768; x <= 768; x += 8) {
            const auto column = heaven.sampleTerrainColumn(x, z);
            if (column.height <= Config::WORLD_MIN_Y - 1) continue;
            ++heavenColumns;
            const int gridX = (x - heavenSampleMin) / heavenSampleStep;
            const int gridZ = (z - heavenSampleMin) / heavenSampleStep;
            heavenMask[static_cast<size_t>(gridZ * heavenSampleSide + gridX)] = 1;
            heavenBiomes.insert(heaven.heavenBiomeAt(x, z));
            const int depth = column.height - column.densityMinY + 1;
            minimumHeavenDepth = std::min(minimumHeavenDepth, depth);
            maximumHeavenDepth = std::max(maximumHeavenDepth, depth);
            require(column.height >= 184 && column.height <= 216 &&
                        depth >= 6 && depth <= 52 &&
                        column.densityMinY >= 172,
                    "heaven main island column exceeded its bounded vertical profile");
            const auto east = heaven.sampleTerrainColumn(x + 1, z);
            const auto south = heaven.sampleTerrainColumn(x, z + 1);
            for (const auto& neighbor : {east, south}) {
                if (neighbor.height <= Config::WORLD_MIN_Y - 1) continue;
                ++heavenAdjacentColumns;
                require(std::abs(neighbor.height - column.height) <= 1,
                        "heaven island summit contains a one-block spike or pit");
            }
        }
    }
    require(heavenColumns > 1000 && heavenBiomes.size() ==
                static_cast<size_t>(WorldGenerator::HEAVEN_BIOME_COUNT),
            "heaven island field lacks density or exclusive biome diversity");
    require(heavenAdjacentColumns > 1000,
            "heaven summit smoothness test sampled too few adjacent columns");

    // Five altitude layers sample independently.  Every layer must appear in
    // the window with its own top/bottom band, stacked bands keep their air
    // gaps, and each layer exposes all eight exclusive biomes.  The shared
    // Biome field must stay a fixed compat alias instead of the overworld
    // palette.
    std::array<size_t, WorldGenerator::HEAVEN_LAYER_COUNT> heavenLayerColumns{};
    std::array<std::set<WorldGenerator::HeavenBiome>,
               WorldGenerator::HEAVEN_LAYER_COUNT> heavenLayerBiomes;
    constexpr std::array<int, WorldGenerator::HEAVEN_LAYER_COUNT> layerTopMin{{
        92, 136, 184, 232, 280}};
    constexpr std::array<int, WorldGenerator::HEAVEN_LAYER_COUNT> layerTopMax{{
        120, 164, 216, 264, 308}};
    constexpr std::array<int, WorldGenerator::HEAVEN_LAYER_COUNT> layerBottomMin{{
        80, 124, 172, 220, 268}};
    for (int z = -1024; z <= 1024; z += 16) {
        for (int x = -1024; x <= 1024; x += 16) {
            const auto layers = heaven.sampleHeavenLayers(x, z);
            for (int layer = 0; layer < WorldGenerator::HEAVEN_LAYER_COUNT;
                 ++layer) {
                const auto& island = layers[static_cast<size_t>(layer)];
                if (!island.present) continue;
                ++heavenLayerColumns[static_cast<size_t>(layer)];
                heavenLayerBiomes[static_cast<size_t>(layer)].insert(
                    island.biome);
                require(island.top >= layerTopMin[static_cast<size_t>(layer)] &&
                            island.top <= layerTopMax[static_cast<size_t>(layer)] &&
                            island.bottom >= layerBottomMin[static_cast<size_t>(layer)] &&
                            island.bottom <= island.top &&
                            island.top - island.bottom + 1 >= 4 &&
                            island.top < Config::WORLD_MAX_Y - 8,
                        "heaven layer exceeded its altitude band");
            }
        }
    }
    for (int layer = 0; layer < WorldGenerator::HEAVEN_LAYER_COUNT; ++layer) {
        require(heavenLayerColumns[static_cast<size_t>(layer)] > 0,
                "Heaven v7 window missed an altitude layer");
        require(heavenLayerBiomes[static_cast<size_t>(layer)].size() ==
                    static_cast<size_t>(WorldGenerator::HEAVEN_BIOME_COUNT),
                "heaven layer did not expose every exclusive biome");
    }
    const auto heavenCompatAlias = [](WorldGenerator::HeavenBiome biome) {
        switch (biome) {
            case WorldGenerator::HeavenBiome::DawnMeadow: return Biome::PLAINS;
            case WorldGenerator::HeavenBiome::SkyrootGrove: return Biome::FOREST;
            case WorldGenerator::HeavenBiome::SunstoneHeights: return Biome::MOUNTAINS;
            case WorldGenerator::HeavenBiome::StarCrystalGarden: return Biome::FLOWER_FOREST;
            case WorldGenerator::HeavenBiome::CloudbloomFields: return Biome::MEADOW;
            case WorldGenerator::HeavenBiome::SkystoneBarrens: return Biome::STONY_SHORE;
            case WorldGenerator::HeavenBiome::GlimmerFen: return Biome::SWAMP;
            case WorldGenerator::HeavenBiome::MoonpearlTerrace: return Biome::MOUNTAINS;
        }
        return Biome::PLAINS;
    };
    for (int z = -1024; z <= 1024; z += 32) {
        for (int x = -1024; x <= 1024; x += 32) {
            require(heaven.sampleTerrainColumn(x, z).biome ==
                        heavenCompatAlias(heaven.heavenBiomeAt(x, z)),
                    "heaven column leaked a non-exclusive overworld biome");
        }
    }
    std::vector<int> heavenComponentAreas;
    for (int gridZ = 0; gridZ < heavenSampleSide; ++gridZ) {
        for (int gridX = 0; gridX < heavenSampleSide; ++gridX) {
            const size_t start = static_cast<size_t>(
                gridZ * heavenSampleSide + gridX);
            if (heavenMask[start] == 0) continue;
            heavenMask[start] = 0;
            std::vector<glm::ivec2> pending{{gridX, gridZ}};
            int area = 0;
            while (!pending.empty()) {
                const glm::ivec2 cell = pending.back();
                pending.pop_back();
                ++area;
                for (const glm::ivec2 offset : {
                         glm::ivec2{1, 0}, glm::ivec2{-1, 0},
                         glm::ivec2{0, 1}, glm::ivec2{0, -1}}) {
                    const int nextX = cell.x + offset.x;
                    const int nextZ = cell.y + offset.y;
                    if (nextX < 0 || nextX >= heavenSampleSide ||
                        nextZ < 0 || nextZ >= heavenSampleSide)
                        continue;
                    const size_t index = static_cast<size_t>(
                        nextZ * heavenSampleSide + nextX);
                    if (heavenMask[index] == 0) continue;
                    heavenMask[index] = 0;
                    pending.push_back({nextX, nextZ});
                }
            }
            heavenComponentAreas.push_back(area);
        }
    }
    std::sort(heavenComponentAreas.begin(), heavenComponentAreas.end());
    require(heavenComponentAreas.size() >= 3 &&
                heavenComponentAreas.back() >=
                    heavenComponentAreas.front() * 3,
            "heaven islands lack irregular group sizes or spacing");
    require(minimumHeavenDepth <= 8 && maximumHeavenDepth >= 20 &&
                maximumHeavenDepth - minimumHeavenDepth >= 10,
            "heaven underside does not vary independently of the island mask");
    require(heaven.getTerrainHeight(0, 0) ==
                heaven.queryHeightBiome(0, 0).height,
            "heaven point height and biome queries disagree");
    require(heaven.chunkCacheVersion() != WorldGenContext::CHUNK_CACHE_VERSION &&
                heaven.generationVersion() != WorldGenContext::GENERATION_VERSION &&
                heaven.generationVersion() == WorldGenerator::HEAVEN_GENERATION_VERSION,
            "Heaven v7 cache and generation versions share the overworld key");

    const glm::ivec3 heavenSpawn = heaven.heavenSpawnBlock();
    const auto originSkyway = heaven.originHeavenSkyway();
    require(heavenSpawn == heavenRepeat.heavenSpawnBlock() &&
                originSkyway.worldX ==
                    heavenRepeat.originHeavenSkyway().worldX &&
                originSkyway.worldZ ==
                    heavenRepeat.originHeavenSkyway().worldZ &&
                heaven.sampleHeavenLayers(heavenSpawn.x, heavenSpawn.z)[2].present &&
                std::hypot(originSkyway.worldX - heavenSpawn.x,
                           originSkyway.worldZ - heavenSpawn.z) <= 32.0,
            "Heaven spawn and origin skyway anchor are not deterministic");
    const glm::ivec3 originCore(originSkyway.worldX,
                                originSkyway.mainFloorY + 1,
                                originSkyway.worldZ);
    const auto skywayUp = heaven.heavenSkywayDestination(originCore, true);
    const auto skywayDown = heaven.heavenSkywayDestination(originCore, false);
    require(skywayUp && skywayDown &&
                std::abs(skywayUp->y -
                    (originSkyway.mainFloorY + 45.01)) < 0.001 &&
                std::abs(skywayDown->y -
                    (originSkyway.mainFloorY - 42.99)) < 0.001,
            "origin skyway does not link adjacent altitude platforms");
    int regularSkyways = 0;
    for (int cellZ = -2; cellZ <= 2; ++cellZ) {
        for (int cellX = -2; cellX <= 2; ++cellX) {
            const auto first = heaven.heavenSkywayForCell(cellX, cellZ);
            const auto repeat = heavenRepeat.heavenSkywayForCell(cellX, cellZ);
            require(first.has_value() == repeat.has_value() &&
                        (!first || (first->worldX == repeat->worldX &&
                                    first->worldZ == repeat->worldZ &&
                                    first->mainFloorY == repeat->mainFloorY)),
                    "regular skyway cell query is not deterministic");
            if (first) ++regularSkyways;
        }
    }
    require(regularSkyways >= 12,
            "skyway network is too sparse for survival traversal");
    const auto floorDivChunk = [](int value) {
        return value >= 0 ? value / Config::CHUNK_SIZE_X
                          : (value - Config::CHUNK_SIZE_X + 1) /
                                Config::CHUNK_SIZE_X;
    };
    auto spawnSkywayChunk = std::make_unique<Chunk>(
        floorDivChunk(originSkyway.worldX),
        floorDivChunk(originSkyway.worldZ));
    heaven.generate(*spawnSkywayChunk);
    const int spawnLocalX = originSkyway.worldX - spawnSkywayChunk->worldX();
    const int spawnLocalZ = originSkyway.worldZ - spawnSkywayChunk->worldZ();
    for (int layer = 0; layer < WorldGenerator::HEAVEN_LAYER_COUNT; ++layer) {
        const int floorY = originSkyway.mainFloorY + (layer - 2) * 44;
        const BlockId floor = spawnSkywayChunk->getBlock(
            spawnLocalX, floorY, spawnLocalZ);
        require((floor == BlockId::SUNSTONE || floor == BlockId::CLOUDSTONE) &&
                    spawnSkywayChunk->getBlock(spawnLocalX, floorY + 1,
                                                spawnLocalZ) ==
                        BlockId::STAR_CRYSTAL,
                "origin skyway chunk is missing a floor or travel core");
    }
    auto heavenSpawnChunk = std::make_unique<Chunk>(
        floorDivChunk(heavenSpawn.x), floorDivChunk(heavenSpawn.z));
    heaven.generate(*heavenSpawnChunk);
    const int safeLocalX = heavenSpawn.x - heavenSpawnChunk->worldX();
    const int safeLocalZ = heavenSpawn.z - heavenSpawnChunk->worldZ();
    require(heavenSpawnChunk->getBlock(safeLocalX, heavenSpawn.y + 1,
                                       safeLocalZ) == BlockId::AIR &&
                heavenSpawnChunk->getBlock(safeLocalX, heavenSpawn.y + 2,
                                            safeLocalZ) == BlockId::AIR,
            "origin skyway obstructed the deterministic Heaven spawn");

    std::vector<std::unique_ptr<Chunk>> heavenRegionOwned;
    std::vector<Chunk*> heavenRegionChunks;
    for (int cz = 0; cz < 3; ++cz) {
        for (int cx = 0; cx < 3; ++cx) {
            heavenRegionOwned.push_back(std::make_unique<Chunk>(cx - 1, cz - 1));
            heavenRegionChunks.push_back(heavenRegionOwned.back().get());
        }
    }
    std::vector<RegionGenerationData::PendingBlock> heavenPending;
    heaven.generateRegion(-1, -1, 3, Config::REGION_PADDING,
                          heavenRegionChunks, heavenPending);
    require(heavenPending.empty(), "heaven generation has no boundary work");
    auto heavenSingleton = std::make_unique<Chunk>(-1, -1);
    heaven.generate(*heavenSingleton);
    for (int y = Config::WORLD_MIN_Y; y < Config::WORLD_MAX_Y; ++y)
        for (int z = 0; z < Config::CHUNK_SIZE_Z; ++z)
            for (int x = 0; x < Config::CHUNK_SIZE_X; ++x)
                require(heavenSingleton->getBlock(x, y, z) ==
                            heavenRegionChunks.front()->getBlock(x, y, z),
                        "heaven singleton differs from region output");
    for (const Chunk* chunk : heavenRegionChunks) {
        require(chunk->getBlock(0, Config::WORLD_MIN_Y, 0) == BlockId::AIR,
                "heaven void incorrectly contains a bottom block");
        for (int z = 0; z < Config::CHUNK_SIZE_Z; ++z)
            for (int x = 0; x < Config::CHUNK_SIZE_X; ++x)
                require(chunk->getBlock(x, Config::WORLD_MIN_Y, z) !=
                            BlockId::BEDROCK,
                        "heaven generated bedrock under an island");
    }

    // v5's five altitude layers, eight exclusive biomes, and the material
    // and structure layer are world-coordinate driven, so a fixed exploration
    // window should expose every visual language without depending on chunk
    // request order.
    std::array<std::array<size_t, WorldGenerator::HEAVEN_BIOME_COUNT>,
               WorldGenerator::HEAVEN_LAYER_COUNT> heavenBiomeCounts{};
    for (int z = -1024; z <= 1024; z += 16) {
        for (int x = -1024; x <= 1024; x += 16) {
            const auto layers = heaven.sampleHeavenLayers(x, z);
            for (int layer = 0; layer < WorldGenerator::HEAVEN_LAYER_COUNT;
                 ++layer) {
                const auto& island = layers[static_cast<size_t>(layer)];
                if (!island.present) continue;
                ++heavenBiomeCounts[static_cast<size_t>(layer)]
                                   [static_cast<size_t>(island.biome)];
            }
        }
    }
    for (const auto& layerCounts : heavenBiomeCounts)
        for (const size_t count : layerCounts)
            require(count > 0,
                    "Heaven v7 exploration window missed a biome or layer");

    const auto floorDiv16 = [](int value) {return value >= 0 ? value / 16 : (value - 15) / 16;};
    std::set<std::pair<int,int>> densityChunks;
    for(int biome=0;biome<WorldGenerator::HEAVEN_BIOME_COUNT;++biome)
        for(int cz=0;cz<16;++cz) for(int cx=0;cx<4;++cx)
            densityChunks.emplace(cx+floorDiv16(biome%2==0?0:64),cz+floorDiv16((biome/2)*256-106));
    std::map<std::pair<int,int>,std::vector<uint16_t>> surveyedBlocks;
    std::array<bool, 10> heavenMaterials{};
    std::array<bool,16> newHeavenMaterials{};
    size_t boundedPools=0;
    bool foundLayer1 = false;
    bool foundLayer2 = false;
    bool foundLayer3 = false;
    bool foundLayer4 = false;
    bool foundLayer5 = false;
    bool foundGeode = false;
    bool foundCloudspire = false;
    bool foundLandmark = false;
    bool foundFallenLog = false;
    bool foundForbiddenBlock = false;
    for (int cz = -16; cz <= 16; ++cz) {
        for (int cx = -16; cx <= 16; ++cx) {
            Chunk chunk(cx, cz);
            heaven.generate(chunk);
            if(densityChunks.count({cx,cz})) chunk.copyRawBlocks(surveyedBlocks[{cx,cz}]);
            for (int y = Config::WORLD_MIN_Y; y < Config::WORLD_MAX_Y; ++y) {
                for (int z = 0; z < Config::CHUNK_SIZE_Z; ++z) {
                    for (int x = 0; x < Config::CHUNK_SIZE_X; ++x) {
                        const BlockId block = chunk.getBlock(x, y, z);
                        if (block == BlockId::BEDROCK) foundForbiddenBlock = true;
                        if (block >= BlockId::MOONSTONE && block <= BlockId::HANGING_CLOUD_VINE)
                            newHeavenMaterials[static_cast<size_t>(block)-253]=true;
                        if (block>=BlockId::SKY_FERN && block<=BlockId::CLOUDBERRY_BUSH)
                            require(supportsBiomePlant(block,chunk.getBlock(x,y-1,z)),
                                    "generated Heaven plants require valid ground support");
                        if (block==BlockId::HANGING_CLOUD_VINE)
                            require(chunk.getBlock(x,y+1,z)!=BlockId::AIR,
                                    "island vines remain attached to their ceiling chain");
                        if (block == BlockId::WATER) {
                            ++boundedPools;
                            bool enclosed=false;
                            const int wx=chunk.worldX()+x, wz=chunk.worldZ()+z;
                            const auto layers=heaven.sampleHeavenLayers(wx,wz);
                            for (int layer=0; layer<WorldGenerator::HEAVEN_LAYER_COUNT; ++layer) {
                                const auto& island=layers[static_cast<size_t>(layer)];
                                if (!island.present || island.top!=y ||
                                    island.biome!=WorldGenerator::HeavenBiome::GlimmerFen) continue;
                                enclosed=chunk.getBlock(x,y-1,z)!=BlockId::AIR;
                                for (const auto& offset : std::array<glm::ivec2,4>{{{1,0},{-1,0},{0,1},{0,-1}}}) {
                                    const auto neighbor=heaven.sampleHeavenLayers(wx+offset.x,wz+offset.y)[static_cast<size_t>(layer)];
                                    enclosed=enclosed && neighbor.present && neighbor.top>=y && neighbor.bottom<y;
                                }
                            }
                            require(enclosed,"Heaven water is confined to supported shallow pools");
                        }
                        const auto rawBlock = static_cast<uint16_t>(block);
                        if (rawBlock >= static_cast<uint16_t>(BlockId::AETHER_GRASS) &&
                            rawBlock <= static_cast<uint16_t>(BlockId::GLOWSHROOM)) {
                            heavenMaterials[static_cast<size_t>(block) -
                                             static_cast<size_t>(BlockId::AETHER_GRASS)] = true;
                        }
                        if (block == BlockId::CLOUDSTONE) {
                            if (y >= 92 && y <= 120) foundLayer1 = true;
                            if (y >= 136 && y <= 164) foundLayer2 = true;
                            if (y >= 184 && y <= 216) foundLayer3 = true;
                            if (y >= 232 && y <= 264) foundLayer4 = true;
                            if (y >= 280 && y <= 308) foundLayer5 = true;
                        }
                        if (block == BlockId::STAR_CRYSTAL &&
                            y - 2 > Config::WORLD_MIN_Y) {
                            const BlockId below = chunk.getBlock(x, y - 1, z);
                            const BlockId below2 = chunk.getBlock(x, y - 2, z);
                            // Geode: stacked crystals over a moss garden.
                            // Cloudspire: crystal finial over its cloudstone
                            // crown. Ruin: crystal over the sunstone altar.
                            if (below == BlockId::STAR_CRYSTAL &&
                                below2 == BlockId::MOSS)
                                foundGeode = true;
                            ArchitecturalBlockState architecture;
                            if (below == BlockId::CLOUDSTONE &&
                                (below2 == BlockId::CLOUDSTONE ||
                                 (decodeArchitecturalBlock(below2,architecture) &&
                                  architecture.material ==
                                      ArchitecturalMaterial::Cloudstone)))
                                    foundCloudspire = true;
                            if (below == BlockId::SUNSTONE &&
                                (below2 == BlockId::SUNSTONE ||
                                 below2 == BlockId::AETHER_GRASS ||
                                 below2 == BlockId::MOSS))
                                foundLandmark = true;
                        }
                    }
                }
            }
        }
    }
    for (size_t i=0; i<newHeavenMaterials.size(); ++i) {
        if (i>=5 && i<=9) continue; // Crafted materials do not generate naturally.
        require(newHeavenMaterials[i],"Heaven window missed a new natural material");
    }
    require(boundedPools>0,"Heaven exploration window missed shallow pools");
    for (const bool found : heavenMaterials)
        require(found, "Heaven v7 window missed a dedicated material");
    require(foundLayer1 && foundLayer2 && foundLayer3 && foundLayer4 &&
                foundLayer5,
            "Heaven v7 window missed an altitude layer");
    require(foundGeode, "Heaven v7 window missed a crystal geode");
    require(foundCloudspire, "Heaven v7 window missed a cloudspire tower");
    require(foundLandmark, "Heaven v7 window missed an Xiguang ruin landmark");
    require(!foundForbiddenBlock,
            "Heaven v7 generated bedrock or an infinite water body");

    // Heaven locate shares the exact cell candidate resolver used above by
    // chunk population. All three dimension-exclusive structures must be
    // discoverable without generating chunks, deterministic, and anchored to
    // an eligible island layer.
    for (const StructureType type : HEAVEN_STRUCTURE_TYPES) {
        const auto located = heaven.locateNearestHeavenStructure(type, 0, 0);
        const auto repeated = heaven.locateNearestHeavenStructure(type, 0, 0);
        require(located.has_value() && repeated.has_value(),
                "Heaven structure locator missed a registered structure");
        require(located->worldX == repeated->worldX &&
                    located->baseY == repeated->baseY &&
                    located->worldZ == repeated->worldZ &&
                    located->type == type,
                "Heaven structure locator is not deterministic");
        const int64_t distanceSquared =
            static_cast<int64_t>(located->worldX) * located->worldX +
            static_cast<int64_t>(located->worldZ) * located->worldZ;
        require(distanceSquared <= 8192LL * 8192LL,
                "Heaven structure locator exceeded its search radius");
        const auto layers = heaven.sampleHeavenLayers(
            located->worldX, located->worldZ);
        bool matchesGeneratedLayer = false;
        for (const auto& layer : layers)
            matchesGeneratedLayer = matchesGeneratedLayer ||
                (layer.present && layer.top == located->baseY);
        require(matchesGeneratedLayer,
                "Heaven structure locator returned a non-island anchor");
    }
    require(!heaven.locateNearestHeavenStructure(
                StructureType::Village, 0, 0),
            "Heaven locator accepted an overworld-only structure");

    // v7 micro-feature density: each exclusive biome owns whole 256-cell
    // bands, so one full deterministic band of each biome (62×256 columns)
    // must decorate a healthy share of its main-layer columns.  The origins
    // use the L3 band formula floorDiv(x+194,256)+2*floorDiv(z+106,256)
    // (mod 8): even bands sit in x∈[0,62), odd bands in x∈[62,128), and the
    // z window of one band spans 256 blocks; a biomeAt guard skips boundary
    // columns.
    for (int biome = 0; biome < WorldGenerator::HEAVEN_BIOME_COUNT; ++biome) {
        const int regionX0 = biome % 2 == 0 ? 0 : 64;
        const int regionZ0 = (biome / 2) * 256 - 106;
        size_t biomeDecorated = 0;
        for (int cz = 0; cz < 16; ++cz) {
            for (int cx = 0; cx < 4; ++cx) {
                Chunk chunk(
                    cx + floorDiv16(regionX0),
                    cz + floorDiv16(regionZ0));
                const auto cached=surveyedBlocks.find({chunk.cx,chunk.cz});
                if(cached!=surveyedBlocks.end()) chunk.loadRawBlocks(cached->second);
                else heaven.generate(chunk);
                for (int z = 0; z < Config::CHUNK_SIZE_Z; z += 2) {
                    for (int x = 0; x < Config::CHUNK_SIZE_X; x += 2) {
                        const int wx = regionX0 + cx * 16 + x;
                        const int wz = regionZ0 + cz * 16 + z;
                        if (wx >= regionX0 + 62) continue;
                        if (heaven.heavenBiomeAt(wx, wz) !=
                            static_cast<WorldGenerator::HeavenBiome>(biome))
                            continue;
                        const auto mainIsland =
                            heaven.sampleHeavenLayers(wx, wz)[2];
                        if (!mainIsland.present ||
                            mainIsland.top + 1 >= Config::WORLD_MAX_Y)
                            continue;
                        const int top = mainIsland.top;
                        if (chunk.getBlock(x, top + 1, z) != BlockId::AIR)
                            ++biomeDecorated;
                        if (biome == 0 && top + 2 < Config::WORLD_MAX_Y &&
                            x + 1 < Config::CHUNK_SIZE_X &&
                            chunk.getBlock(x, top + 1, z) ==
                                BlockId::SKYROOT_WOOD &&
                            chunk.getBlock(x + 1, top + 1, z) ==
                                BlockId::SKYROOT_WOOD &&
                            chunk.getBlock(x, top + 2, z) == BlockId::AIR)
                            foundFallenLog = true;
                    }
                }
            }
        }
        require(biomeDecorated >= 30,
                ("Heaven v7 biome " + std::to_string(biome) +
                 " lacked surface decoration (decorated " +
                 std::to_string(biomeDecorated) + ")").c_str());
    }
    require(foundFallenLog, "Heaven v7 window missed a fallen skyroot log");

}


#include "HeavenMigrationIntegration.h"

#include "NetherGenerationIntegration.h"

int main(int argc,char** argv) try {
    installHeavenFixture();
    const std::string scenario=argc==2 ? argv[1] : "--all";
    const auto run=[](const char* name,void (*test)()) {
        const auto start=std::chrono::steady_clock::now();
        test();
        std::cout<<name<<" seconds="<<std::chrono::duration<double>(std::chrono::steady_clock::now()-start).count()<<'\n';
    };
    if(scenario=="--nether-tests") run("nether",testNether);
    else if(scenario=="--heaven-migration-tests") run("heaven-migration",testHeavenMigration);
    else if(scenario=="--heaven-migration-benchmark") run("heaven-migration-benchmark",benchmarkHeavenMigration);
    else if(scenario=="--village-layout-tests") run("village",testVillageLayouts);
    else if(scenario=="--overworld-tests") run("overworld",testOverworld);
    else if(scenario=="--structure-tests") run("structures",testOverworldStructures);
    else if(scenario=="--ore-tests") run("ores",testOverworldOres);
    else if(scenario=="--mesh-tests") run("meshes",testWorldMeshContracts);
    else if(scenario=="--ecology-tests") {run("surface-ecology",testBiomeSurfaceEcology);run("ecology-formations",testEcologyFormations);run("structure-blueprints",testNewStructureBlueprints);}
    else if(scenario=="--heaven-tests") run("heaven",testHeaven);
    else if(scenario=="--all") {run("overworld",testOverworld);run("structures",testOverworldStructures);run("ores",testOverworldOres);run("meshes",testWorldMeshContracts);run("surface-ecology",testBiomeSurfaceEcology);run("ecology-formations",testEcologyFormations);run("structure-blueprints",testNewStructureBlueprints);run("heaven",testHeaven);}
    else {std::cerr<<"Unknown world generation scenario\n";return 2;}
}

catch (...) { return TestSupport::reportUnhandledException(__FILE__); }
