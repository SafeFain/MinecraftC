#include "renderer/CloudRenderData.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <stdexcept>

namespace {
uint64_t cloudHash(uint64_t seed, int x, int z) {
    uint64_t value = seed ^ static_cast<uint64_t>(static_cast<int64_t>(x)) *
        0x9E3779B97F4A7C15ULL;
    value ^= static_cast<uint64_t>(static_cast<int64_t>(z)) *
             0xD1B54A32D192ED03ULL;
    value ^= value >> 30;
    value *= 0xBF58476D1CE4E5B9ULL;
    value ^= value >> 27;
    value *= 0x94D049BB133111EBULL;
    return value ^ (value >> 31);
}

int floorDiv(int value, int divisor) {
    int quotient = value / divisor;
    if (value % divisor < 0) --quotient;
    return quotient;
}

float cloudRandom(uint64_t seed, int x, int z) {
    return static_cast<float>(cloudHash(seed, x, z) & 0xFFFFFFULL) /
           static_cast<float>(0xFFFFFFULL);
}

float cloudValueNoise(uint64_t seed, int x, int z, int scale) {
    const int x0 = floorDiv(x, scale);
    const int z0 = floorDiv(z, scale);
    float tx = static_cast<float>(x - x0 * scale) / static_cast<float>(scale);
    float tz = static_cast<float>(z - z0 * scale) / static_cast<float>(scale);
    tx = tx * tx * (3.0f - 2.0f * tx);
    tz = tz * tz * (3.0f - 2.0f * tz);
    const float a = cloudRandom(seed, x0, z0);
    const float b = cloudRandom(seed, x0 + 1, z0);
    const float c = cloudRandom(seed, x0, z0 + 1);
    const float d = cloudRandom(seed, x0 + 1, z0 + 1);
    return (a + (b - a) * tx) * (1.0f - tz) +
           (c + (d - c) * tx) * tz;
}

float cloudDensity(uint64_t seed, int x, int z) {
    const float broad = cloudValueNoise(seed, x, z, 8);
    const float detail = cloudValueNoise(
        seed ^ 0xA0761D6478BD642FULL, x + 37, z - 53, 4);
    return broad * 0.70f + detail * 0.30f;
}
} // namespace

CloudView cloudView(const glm::dvec3& playerPosition, float timeSeconds,
                    int renderDistanceBlocks, CloudLayerStyle style) {
    CloudView result;
    result.style = style;
    result.radius = std::clamp(
        (renderDistanceBlocks + CLOUD_CELL_SIZE - 1) / CLOUD_CELL_SIZE,
        1, MAX_CLOUD_RADIUS);
    const double drift = static_cast<double>(timeSeconds) * 0.8;
    result.centerX = static_cast<int>(std::floor(
        (playerPosition.x - drift) / CLOUD_CELL_SIZE));
    result.centerZ = static_cast<int>(std::floor(
        playerPosition.z / CLOUD_CELL_SIZE));
    result.origin = {
        static_cast<float>(static_cast<double>(result.centerX) * CLOUD_CELL_SIZE +
                           drift - playerPosition.x), 0.0f,
        static_cast<float>(static_cast<double>(result.centerZ) * CLOUD_CELL_SIZE -
                           playerPosition.z)};
    return result;
}

namespace {
// The horizontal thresholds and drift stay identical at every resolution.
// Only the densest parts of the same continuous field grow downwards.
uint8_t cloudLayers(float density) {
    if (density < 0.53f) return 0;
    if (density < 0.68f) return 2;
    if (density < 0.74f) return 6;
    return density < 0.81f ? 7 : 15;
}

std::vector<CloudInstance> cloudBoxes(uint64_t worldSeed, int centerX, int centerZ,
    int radius, CloudLayerStyle style, int extent) {
    if (radius < 1 || radius > MAX_CLOUD_RADIUS)
        throw std::invalid_argument("Cloud radius is outside the supported range");
    if (style == CloudLayerStyle::Suppressed) return {};

    struct Cell { int x, z, size; uint8_t layers; };
    std::vector<Cell> cells;
    const int diameter = extent * 2 + 1;
    std::vector<uint8_t> coverage(static_cast<size_t>(diameter * diameter), 0);
    const int minX = centerX - extent;
    const int minZ = centerZ - extent;
    const int maxX = centerX + extent + 1;
    const int maxZ = centerZ + extent + 1;
    const auto buildCell = [&](const auto& self, int x, int z, int size) -> void {
        if (x >= maxX || z >= maxZ || x + size <= minX || z + size <= minZ)
            return;
        const int nearestX = std::clamp(centerX, x, x + size - 1);
        const int nearestZ = std::clamp(centerZ, z, z + size - 1);
        const int distance = std::max(std::abs(nearestX - centerX),
                                      std::abs(nearestZ - centerZ));
        const int scale = distance <= radius ? 1 :
            distance <= std::max(radius * 2, 32) ? 2 :
            distance <= std::max(radius * 4, 64) ? 4 :
            Config::CLOUD_LOD_MAX_CELL_SCALE;
        // Subdivide crossing cells instead of snapping the near boundary to a
        // coarse grid. This preserves every exact near cell, even at negatives.
        if (size > 1 && (size > scale || x < minX || z < minZ ||
                         x + size > maxX || z + size > maxZ)) {
            const int half = size / 2;
            self(self, x, z, half);
            self(self, x + half, z, half);
            self(self, x, z + half, half);
            self(self, x + half, z + half, half);
            return;
        }
        const float density = cloudDensity(worldSeed, x + size / 2, z + size / 2);
        const uint8_t layers = cloudLayers(density);
        if (!layers) return;
        cells.push_back({x, z, size, layers});
        for (int dz = 0; dz < size; ++dz)
            for (int dx = 0; dx < size; ++dx)
                coverage[static_cast<size_t>(x + dx - minX +
                    (z + dz - minZ) * diameter)] = layers;
    };
    constexpr int maxScale = Config::CLOUD_LOD_MAX_CELL_SCALE;
    static_assert(maxScale == 8, "Cloud LOD subdivision requires the 1/2/4/8 tiers");
    for (int z = floorDiv(minZ, maxScale) * maxScale; z < maxZ; z += maxScale)
        for (int x = floorDiv(minX, maxScale) * maxScale; x < maxX; x += maxScale)
            buildCell(buildCell, x, z, maxScale);

    const auto occupied = [&](int x, int z, uint8_t layer) {
        return x >= minX && z >= minZ && x < maxX && z < maxZ &&
            (coverage[static_cast<size_t>(x - minX + (z - minZ) * diameter)] & layer);
    };
    // Partial LOD side runs and adjacent columns share the same optical samples.
    // Zero is the sentinel. Avoid repeating four noise evaluations per corner.
    const int stride = diameter + 1;
    std::vector<uint8_t> samples(static_cast<size_t>(stride * stride));
    const auto cornerDensity = [&](int cx, int cz) {
        auto& sample = samples[static_cast<size_t>(cx - minX + (cz - minZ) * stride)];
        if (!sample) {
            float thickness = 0.0f;
            for (int dz = -1; dz <= 0; ++dz) for (int dx = -1; dx <= 0; ++dx) {
                const float d = cloudDensity(worldSeed, cx + dx, cz + dz);
                thickness += std::clamp((d - 0.42f) * 2.0f, 0.0f, 1.0f);
            }
            sample = static_cast<uint8_t>(1 + std::lround(thickness * 63.5f));
        }
        return sample;
    };
    const auto cornersAt = [&](int x, int z, int w, int d) {
        return std::array{cornerDensity(x,z), cornerDensity(x+w,z),
                          cornerDensity(x,z+d), cornerDensity(x+w,z+d)};
    };
    std::vector<CloudInstance> instances;
    instances.reserve(cells.size() * 2);
    for (const Cell& cell : cells) {
        const auto corners = cornersAt(cell.x, cell.z, cell.size, cell.size);
        for (int layer = 0; layer < CLOUD_LAYER_COUNT; ++layer) {
            const uint8_t bit = static_cast<uint8_t>(1u << layer);
            if (!(cell.layers & bit)) continue;
            CloudInstance box{
                static_cast<float>((cell.x - centerX) * CLOUD_CELL_SIZE),
                CLOUD_HEIGHTS[layer],
                static_cast<float>((cell.z - centerZ) * CLOUD_CELL_SIZE),
                static_cast<float>(cell.size * CLOUD_CELL_SIZE),
                static_cast<float>(cell.size * CLOUD_CELL_SIZE),
                CLOUD_HEIGHTS[layer + 1] - CLOUD_HEIGHTS[layer], 0, corners};
            if (!(cell.layers & (bit >> 1))) box.visibleFaces |= CloudNegativeY;
            if (!(cell.layers & (bit << 1))) box.visibleFaces |= CloudPositiveY;
            const auto addSide = [&](uint32_t face, bool alongZ, int nx, int nz) {
                int start = -1;
                for (int i = 0; i <= cell.size; ++i) {
                    const bool exposed = i < cell.size && !occupied(
                        nx + (alongZ ? 0 : i), nz + (alongZ ? i : 0), bit);
                    if (exposed && start < 0) start = i;
                    if (exposed || start < 0) continue;
                    if (start == 0 && i == cell.size) {
                        box.visibleFaces |= face;
                    } else {
                        // A coarse side may touch both occupied and empty fine
                        // neighbors. Emit only its exposed runs, never an inner wall.
                        CloudInstance side = box;
                        side.visibleFaces = face;
                        if (alongZ) {
                            side.z += start * CLOUD_CELL_SIZE;
                            side.depth = static_cast<float>((i - start) * CLOUD_CELL_SIZE);
                        } else {
                            side.x += start * CLOUD_CELL_SIZE;
                            side.width = static_cast<float>((i - start) * CLOUD_CELL_SIZE);
                        }
                        side.cornerDensity = alongZ
                            ? cornersAt(cell.x, cell.z + start, cell.size, i - start)
                            : cornersAt(cell.x + start, cell.z, i - start, cell.size);
                        instances.push_back(side);
                    }
                    start = -1;
                }
            };
            addSide(CloudNegativeX, true, cell.x - 1, cell.z);
            addSide(CloudPositiveX, true, cell.x + cell.size, cell.z);
            addSide(CloudNegativeZ, false, cell.x, cell.z - 1);
            addSide(CloudPositiveZ, false, cell.x, cell.z + cell.size);
            if (box.visibleFaces) instances.push_back(box);
        }
    }
    return instances;
}

} // namespace

std::vector<CloudInstance> buildCloudInstances(uint64_t seed, int x, int z,
    int radius, CloudLayerStyle style) {
    return cloudBoxes(seed, x, z, radius, style, radius);
}

std::vector<CloudInstance> buildCloudLodInstances(uint64_t seed, int x, int z,
    int radius, CloudLayerStyle style) {
    return cloudBoxes(seed, x, z, radius, style, CLOUD_LOD_RADIUS);
}

glm::vec4 cloudNearRegion(const glm::dvec3& playerPosition, int distanceChunks) {
    const double chunkX = std::floor(playerPosition.x / Config::CHUNK_SIZE_X);
    const double chunkZ = std::floor(playerPosition.z / Config::CHUNK_SIZE_Z);
    return {
        static_cast<float>(chunkX * Config::CHUNK_SIZE_X - playerPosition.x),
        static_cast<float>(chunkZ * Config::CHUNK_SIZE_Z - playerPosition.z),
        static_cast<float>(distanceChunks * distanceChunks),
        static_cast<float>(Config::CHUNK_SIZE_X)};
}
