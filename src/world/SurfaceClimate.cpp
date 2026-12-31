#include "world/SurfaceClimate.h"
#include "world/ChunkMesh.h"
#include "world/ChunkMeshState.h"
#include "world/LodTileKey.h"
#include "world/WorldGenerator.h"

namespace {
bool enabled(const WorldGenerator& generator) {
    return !naturalSurfaceTypes().empty() && generator.dimension() == DimensionId::Overworld &&
           !generator.customGenerator();
}

SurfaceClimate sample(const WorldGenerator& generator, int x, int z, int size) {
    SurfaceClimate result;
    result.size = static_cast<float>(size);
    if (generator.worldType() == WorldType::Superflat) return result;
    for (int i = 0; i < 4; ++i) {
        const auto c = generator.sampleTerrainColumn(x + (i%2)*size, z + (i/2)*size);
        const float wet = c.biome == Biome::SWAMP || c.biome == Biome::JUNGLE ||
                          c.biome == Biome::LUSH_VALLEY ? 0.26f : 0.0f;
        const float dry = c.biome == Biome::DESERT || c.biome == Biome::BADLANDS ||
                          c.biome == Biome::SAVANNA ? 0.32f : 0.0f;
        const float altitude = std::max(0, c.height - Config::SEA_LEVEL) / 115.0f;
        result.corners[i] = {
            std::clamp(1.55f*c.climate.humidity + wet - dry + 0.55f*c.riverWeight -
                       0.38f*c.slope, -1.0f, 1.0f),
            std::clamp(1.55f*c.climate.temperature - altitude, -1.0f, 1.0f),
            static_cast<float>(c.height)};
    }
    return result;
}
}

const SurfaceClimate* chunkClimate(ChunkMeshState& state, const Chunk& chunk, const WorldGenerator& generator) {
    if (!enabled(generator)) return nullptr;
    std::call_once(state.climateReady, [&] {
        state.surfaceClimate = sample(generator, chunk.worldX(), chunk.worldZ(), Config::CHUNK_SIZE_X);
    });
    return &state.surfaceClimate;
}

void applyLodClimate(ChunkMesh& mesh, const WorldGenerator& generator, const LodTileKey& key) {
    if (!enabled(generator) || mesh.vertices.empty()) return;
    const int size = Config::CHUNK_SIZE_X << key.level;
    const auto climate = sample(generator, key.x*size, key.z*size, size);
    const auto& types = naturalSurfaceTypes();
    for (auto& vertex : mesh.vertices) {
        const auto tile = static_cast<size_t>(vertex.tile);
        if (vertex.alpha == 1.0f && tile < types.size() && types[tile])
            vertex.alpha = climate.encode(vertex.px, vertex.py, vertex.pz, types[tile], 0);
    }
}
