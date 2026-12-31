#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>

class WorldGenerator;
class Chunk;
struct ChunkMesh;
struct ChunkMeshState;
struct LodTileKey;

// Transient, shared grid corners. Values are independent of the loaded ring.
struct SurfaceClimate {
    struct Sample { float moisture = 0, warmth = 0, ground = 0; };
    std::array<Sample, 4> corners{};
    float size = 16.0f;

    // Negative alpha is reserved for fully opaque terrain. All 24 payload
    // bits are exact in a float. The vertex shader restores opaque coverage.
    float encode(float x, float y, float z, uint8_t kind, uint16_t edges) const {
        const auto interpolate = [&](float Sample::*field) {
            return std::lerp(std::lerp(corners[0].*field, corners[1].*field, x/size),
                             std::lerp(corners[2].*field, corners[3].*field, x/size), z/size);
        };
        const float exposure = std::clamp((y - interpolate(&Sample::ground) + 24.0f)/20.0f, 0.0f, 1.0f);
        const auto quantize = [&](float value, float scale) {
            return static_cast<uint32_t>(std::round(std::clamp(value*exposure,-1.0f,1.0f)*scale + scale));
        };
        return -static_cast<float>(kind | (uint32_t(edges)<<3) |
            (quantize(interpolate(&Sample::moisture),15)<<15) |
            (quantize(interpolate(&Sample::warmth),7)<<20));
    }
};

const SurfaceClimate* chunkClimate(ChunkMeshState& state, const Chunk& chunk, const WorldGenerator& generator);
void applyLodClimate(ChunkMesh& mesh, const WorldGenerator& generator, const LodTileKey& key);
