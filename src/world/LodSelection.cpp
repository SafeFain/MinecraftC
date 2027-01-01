#include "world/LodInternal.h"
#include "Config.h"
#include <cmath>

using LodDetail::floorDiv;

std::vector<LodTerrainSystem::Request> LodTerrainSystem::selectTiles(
    const LodSettings& settings, int chunkCenterX, int chunkCenterZ, int nearDistance,
    const std::unordered_set<uint64_t>& fallback) {
    std::vector<Request> desired;
    const int quality = lodHorizontalQuality(settings.precision);
    // Keep two full chunk rings of overlap so an asynchronously missing near
    // mesh still has stable terrain behind it. Unlike the former fixed
    // eight-block cutoff, this follows the player's render-distance setting.
    const float inner = static_cast<float>(
        std::max(0, nearDistance - 2) * Config::CHUNK_SIZE_X);
    const float outer = static_cast<float>(settings.distanceChunks * Config::CHUNK_SIZE_X);
    const float centerX = static_cast<float>(chunkCenterX * Config::CHUNK_SIZE_X + 8);
    const float centerZ = static_cast<float>(chunkCenterZ * Config::CHUNK_SIZE_Z + 8);
    // Level 12 reaches 4096-block cells, which is required for the 4096-chunk
    // hard limit at the low precision preset without expanding the outer ring.
    constexpr int maximumLevel = 12;
    // Request a small guard band before a tile reaches either visible edge.
    // At normal movement speeds this gives the worker lane multiple frames to
    // generate and upload it instead of exposing sky at the moving frontier.
    constexpr float prefetchDistance = 2.0f * Config::CHUNK_SIZE_X;
    // Always hand the real terrain to a one-block LOD grid before coarsening.
    // Without this band a large near render distance can skip level zero and
    // meet a two- or four-block ocean mesh directly at the visible boundary.
    constexpr float fineBoundaryBand = Config::CHUNK_SIZE_X;
    struct Band {
        int level;
        int tileSize;
        float minimum;
        float maximum;
    };
    std::vector<Band> bands;
    float previousMaximum = inner;
    for (int level = 0; level <= maximumLevel; ++level) {
        const int cellSize = 1 << level;
        const int tileSize = LodTileData::SIDE * cellSize;
        const float nominalMinimum = level == 0
            ? inner : cellSize * quality * 0.5f;
        const float minimum = std::max(previousMaximum, nominalMinimum);
        float levelMaximum = level == maximumLevel
            ? outer : static_cast<float>(cellSize * quality);
        if (level == 0)
            levelMaximum = std::max(levelMaximum, inner + fineBoundaryBand);
        const float maximum = std::min(outer, levelMaximum);
        if (maximum <= minimum) continue;
        bands.push_back({level, tileSize, minimum, maximum});
        previousMaximum = maximum;
    }
    for (size_t bandIndex = 0; bandIndex < bands.size(); ++bandIndex) {
        const Band& band = bands[bandIndex];
        const int level = band.level;
        const int tileSize = band.tileSize;
        const float minimum = band.minimum;
        const float maximum = band.maximum;
        // Both sides of a precision transition classify the same complete
        // coarse tile. Keep every fine tile in that coarse footprint resident.
        const float minimumGrid = bandIndex == 0 ? 0.0f :
            static_cast<float>(tileSize);
        const float maximumGrid = bandIndex + 1 == bands.size() ? 0.0f :
            static_cast<float>(bands[bandIndex + 1].tileSize);
        const float selectionPadding = level == 0
            ? fineBoundaryBand : prefetchDistance;
        const float boundsPadding = selectionPadding +
            (maximumGrid > 0.0f ? maximumGrid : 0.0f);
        const int minTileX = floorDiv(static_cast<int>(std::floor(
            centerX - maximum - boundsPadding)), tileSize);
        const int maxTileX = floorDiv(static_cast<int>(std::floor(
            centerX + maximum + boundsPadding)), tileSize);
        const int minTileZ = floorDiv(static_cast<int>(std::floor(
            centerZ - maximum - boundsPadding)), tileSize);
        const int maxTileZ = floorDiv(static_cast<int>(std::floor(
            centerZ + maximum + boundsPadding)), tileSize);
        for (int tz = minTileZ; tz <= maxTileZ; ++tz) {
            for (int tx = minTileX; tx <= maxTileX; ++tx) {
                const float tileCenterX = (tx + 0.5f) * tileSize;
                const float tileCenterZ = (tz + 0.5f) * tileSize;
                const float dx = tileCenterX - centerX;
                const float dz = tileCenterZ - centerZ;
                const float distance = std::sqrt(dx * dx + dz * dz);
                const float margin = tileSize * 0.72f;
                if (minimumGrid > 0.0f
                        ? distance + selectionPadding < minimum
                        : distance + margin + selectionPadding < minimum)
                    continue;
                if (maximumGrid > 0.0f) {
                    const int grid = static_cast<int>(maximumGrid);
                    const float parentX =
                        (floorDiv(tx * tileSize, grid) + 0.5f) * grid;
                    const float parentZ =
                        (floorDiv(tz * tileSize, grid) + 0.5f) * grid;
                    const float parentDx = parentX - centerX;
                    const float parentDz = parentZ - centerZ;
                    if (std::sqrt(parentDx * parentDx + parentDz * parentDz)
                        >= maximum + selectionPadding)
                        continue;
                } else if (distance - margin - selectionPadding > maximum) {
                    continue;
                }
                desired.push_back({{tx, tz, static_cast<uint8_t>(level)},
                    minimum, maximum, dx * dx + dz * dz,
                    minimumGrid, maximumGrid});
            }
        }
    }

    // The configured inner boundary assumes every near chunk already has a
    // GPU mesh. During fast movement that is temporarily false: retiring the
    // level-zero tile first exposes sky until generation, meshing and upload
    // catch up. Retain/request only the missing chunks as a transient backing
    // layer. The normal chunks are drawn after the LOD depth clear, so each
    // fallback disappears cleanly as soon as its replacement becomes ready.
    if (inner > 0.0f) {
        for (uint64_t packed : fallback) {
            const int chunkX = static_cast<int>(
                static_cast<int32_t>(packed >> 32));
            const int chunkZ = static_cast<int>(
                static_cast<int32_t>(packed & 0xffffffffu));
            const float tileCenterX =
                static_cast<float>(chunkX * Config::CHUNK_SIZE_X + 8);
            const float tileCenterZ =
                static_cast<float>(chunkZ * Config::CHUNK_SIZE_Z + 8);
            const float dx = tileCenterX - centerX;
            const float dz = tileCenterZ - centerZ;
            const float distance2 = dx * dx + dz * dz;
            constexpr float tileRadius = Config::CHUNK_SIZE_X * 0.72f;
            if (std::sqrt(distance2) - tileRadius >= inner) continue;

            const LodTileKey key{chunkX, chunkZ, 0};
            const auto existing = std::find_if(
                desired.begin(), desired.end(),
                [&key](const Request& request) { return request.key == key; });
            if (existing != desired.end()) {
                existing->minimumDistance = 0.0f;
                existing->maximumDistance =
                    std::max(existing->maximumDistance, inner);
                existing->distance2 = distance2;
            } else {
                desired.push_back({key, 0.0f, inner, distance2});
            }
        }
    }
    std::sort(desired.begin(), desired.end(),
        [](const Request& a, const Request& b) { return a.distance2 < b.distance2; });

    return desired;
}

size_t LodTerrainSystem::selectedTileCountAtLevel(uint8_t level) const {
    return static_cast<size_t>(std::count_if(
        m_desired.begin(), m_desired.end(), [level](const Request& request) {
            return request.key.level == level;
        }));
}

bool LodTerrainSystem::isTileSelected(const LodTileKey& key) const {
    return std::any_of(m_desired.begin(), m_desired.end(),
        [&key](const Request& request) { return request.key == key; });
}

size_t LodTerrainSystem::residentTileCount() const {
    return static_cast<size_t>(std::count_if(
        m_tiles.begin(), m_tiles.end(), [](const auto& entry) {
            return entry.second->resident;
        }));
}

bool LodTerrainSystem::coverageReady() const {
    if (!m_settings.enabled) return true;
    if (m_selectionDirty) return false;
    return std::all_of(m_desired.begin(), m_desired.end(), [this](const Request& request) {
        const auto found = m_tiles.find(request.key);
        return found != m_tiles.end() && found->second->resident &&
            (found->second->mesh.gpuReady ||
             (found->second->mesh.indexCount == 0 &&
              !found->second->pendingMesh));
    });
}

float LodTerrainSystem::coverageFraction() const {
    if (!m_settings.enabled || (!m_selectionDirty && m_desired.empty()))
        return 1.0f;
    if (m_selectionDirty || m_desired.empty()) return 0.0f;
    const size_t ready = static_cast<size_t>(std::count_if(
        m_desired.begin(), m_desired.end(), [this](const Request& request) {
            const auto found = m_tiles.find(request.key);
            return found != m_tiles.end() && found->second->resident &&
                (found->second->mesh.gpuReady ||
                 (found->second->mesh.indexCount == 0 &&
                  !found->second->pendingMesh));
        }));
    return static_cast<float>(ready) / static_cast<float>(m_desired.size());
}

size_t LodTerrainSystem::residentTileCountAtLevel(uint8_t level) const {
    return static_cast<size_t>(std::count_if(
        m_tiles.begin(), m_tiles.end(), [level](const auto& entry) {
            return entry.first.level == level && entry.second->resident;
        }));
}

float LodTerrainSystem::selectedMinimumDistanceAtLevel(uint8_t level) const {
    float distance = std::numeric_limits<float>::max();
    for (const Request& request : m_desired) {
        if (request.key.level == level)
            distance = std::min(distance, request.minimumDistance);
    }
    return distance;
}

float LodTerrainSystem::selectedMaximumDistance() const {
    float distance = 0.0f;
    for (const Request& request : m_desired)
        distance = std::max(distance, request.maximumDistance);
    return distance;
}

std::vector<LodTileKey> LodTerrainSystem::selectedTiles() const {
    std::vector<LodTileKey> result;
    for (const auto& request : m_desired) result.push_back(request.key);
    return result;
}
