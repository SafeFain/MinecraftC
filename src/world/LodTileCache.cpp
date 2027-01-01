#include "world/LodInternal.h"
#include "world/WorldGenerator.h"
#include "plugins/ContentQueries.h"
#include "Config.h"

#include "core/Platform.h"
#include <fstream>
#include <type_traits>

using namespace LodDetail;

namespace {
constexpr uint32_t CACHE_REVISION = 7;
constexpr char MAGIC[] = {'M', 'C', 'L', 'D'};

using Bytes = std::vector<uint8_t>;

uint64_t checksum(const Bytes& bytes) {
    uint64_t value = 1469598103934665603ULL;
    for (uint8_t byte : bytes) {
        value ^= byte;
        value *= 1099511628211ULL;
    }
    return value;
}

template<typename T>
void append(Bytes& bytes, T value) {
    using U = std::make_unsigned_t<T>;
    U encoded = static_cast<U>(value);
    for (size_t i = 0; i < sizeof(T); ++i)
        bytes.push_back(static_cast<uint8_t>((encoded >> (i * 8)) & 0xffu));
}

template<typename T>
bool read(const Bytes& bytes, size_t& cursor, T& value) {
    if (cursor + sizeof(T) > bytes.size()) return false;
    using U = std::make_unsigned_t<T>;
    U encoded = 0;
    for (size_t i = 0; i < sizeof(T); ++i)
        encoded |= static_cast<U>(bytes[cursor++]) << (i * 8);
    value = static_cast<T>(encoded);
    return true;
}

Bytes encodeTile(const LodTileData& tile) {
    Bytes payload;
    payload.reserve(4096);
    for (const LodColumn& column : tile.columns) {
        append<uint8_t>(payload, static_cast<uint8_t>(column.exact));
        append<uint16_t>(payload, static_cast<uint16_t>(column.spans.size()));
        for (size_t i = 0; i < column.spans.size(); ++i) {
            append<int16_t>(payload, column.spans[i].bottom);
            append<int16_t>(payload, column.spans[i].top);
            append<uint16_t>(payload, static_cast<uint16_t>(column.spans[i].block));
        }
    }
    return payload;
}

bool decodeTile(const Bytes& payload, LodTileData& tile, const Plugins::ContentState& registry) {
    size_t cursor = 0;
    for (LodColumn& column : tile.columns) {
        uint8_t exact = 0;
        uint16_t count = 0;
        if (!read(payload, cursor, exact) || !read(payload, cursor, count) ||
            count > Config::WORLD_HEIGHT)
            return false;
        column.exact = exact != 0;
        column.spans.clear();
        column.spans.reserve(count);
        for (uint16_t i = 0; i < count; ++i) {
            LodSpan span;
            uint16_t block = 0;
            if (!read(payload, cursor, span.bottom) ||
                !read(payload, cursor, span.top) ||
                !read(payload, cursor, block) ||
                span.bottom > span.top ||
                !isValidBlockId(static_cast<BlockId>(block), registry))
                return false;
            span.block = static_cast<BlockId>(block);
            column.spans.push_back(span);
        }
    }
    return cursor == payload.size();
}

uint64_t cacheSamplingIdentity(const WorldGenerator& generator,bool exact) {
    // Exact edited columns describe world data, independently of the distant
    // approximation policy. Retain them across LOD-only revision changes.
    return exact?Plugins::generationFingerprint(generator.generationConfig())^
        generator.pluginStructureFingerprint():generator.lodSamplingFingerprint();
}

} // namespace

namespace LodDetail {
bool writeTileFile(const std::filesystem::path& path, const LodTileKey& key,
                   const WorldGenerator& generator, const LodTileData& tile,bool exact) {
    const Bytes payload = encodeTile(tile);
    Bytes file;
    file.insert(file.end(), std::begin(MAGIC), std::end(MAGIC));
    append<uint32_t>(file, CACHE_REVISION);
    append<uint64_t>(file, generator.getSeed());
    append<uint32_t>(file, generator.generationVersion());
    append<uint64_t>(file,cacheSamplingIdentity(generator,exact));
    append<uint8_t>(file, static_cast<uint8_t>(generator.worldType()));
    const auto dimensionKey=Plugins::dimensionKey(generator.dimension(), generator.content());
    append<uint64_t>(file,checksum(Bytes(dimensionKey.begin(),dimensionKey.end())));
    append<int32_t>(file, key.x);
    append<int32_t>(file, key.z);
    append<uint8_t>(file, key.level);
    append<uint32_t>(file, static_cast<uint32_t>(payload.size()));
    append<uint64_t>(file, checksum(payload));
    file.insert(file.end(), payload.begin(), payload.end());

    std::error_code error;
    std::filesystem::create_directories(path.parent_path(), error);
    auto temporary = path;
    temporary += ".tmp";
    std::ofstream output(temporary, std::ios::binary | std::ios::trunc);
    if (!output) return false;
    output.write(reinterpret_cast<const char*>(file.data()),
                 static_cast<std::streamsize>(file.size()));
    output.close();
    if (!output) return false;
    if (Platform::replaceFileAtomically(temporary, path, error)) return true;
    std::filesystem::remove(temporary, error);
    return false;
}

bool readTileFile(const std::filesystem::path& path, const LodTileKey& expected,
                  const WorldGenerator& generator, LodTileData& tile,bool exact) {
    std::ifstream input(path, std::ios::binary);
    if (!input) return false;
    Bytes file((std::istreambuf_iterator<char>(input)), {});
    if (file.size() < 4 || !std::equal(std::begin(MAGIC), std::end(MAGIC), file.begin()))
        return false;
    size_t cursor = 4;
    uint32_t revision = 0, generation = 0, size = 0;
    uint64_t seed = 0, expectedHash = 0;
    uint8_t worldType = 0, level = 0;
    uint64_t dimension = 0;
    int32_t x = 0, z = 0;
    uint64_t generationFingerprint=0;
    if (!read(file, cursor, revision) || !read(file, cursor, seed) ||
        !read(file, cursor, generation) || !read(file,cursor,generationFingerprint) || !read(file, cursor, worldType) ||
        !read(file, cursor, dimension) || !read(file, cursor, x) ||
        !read(file, cursor, z) || !read(file, cursor, level) ||
        !read(file, cursor, size) || !read(file, cursor, expectedHash))
        return false;
    if (revision != CACHE_REVISION || seed != generator.getSeed() ||
        generation != generator.generationVersion() || generationFingerprint!=cacheSamplingIdentity(generator,exact) ||
        worldType != static_cast<uint8_t>(generator.worldType()) ||
        dimension != ([&]{const auto key=Plugins::dimensionKey(generator.dimension(), generator.content());return checksum(Bytes(key.begin(),key.end()));}()) ||
        x != expected.x || z != expected.z || level != expected.level ||
        cursor + size != file.size())
        return false;
    Bytes payload(file.begin() + static_cast<std::ptrdiff_t>(cursor), file.end());
    return checksum(payload) == expectedHash && decodeTile(payload, tile, generator.content());
}

std::filesystem::path tilePath(const std::filesystem::path& root,
                               const LodTileKey& key) {
    return root / "tiles" / ("t_" + std::to_string(key.level) + "_" +
        std::to_string(key.x) + "_" + std::to_string(key.z) + ".lod");
}

std::filesystem::path exactPath(const std::filesystem::path& root, int cx, int cz) {
    return root / "exact" /
        ("c_" + std::to_string(cx) + "_" + std::to_string(cz) + ".lod");
}

LodExactNeighborTiles readExactNeighbors(const std::filesystem::path& root,
                                         const WorldGenerator& generator,
                                         int cx, int cz) {
    LodExactNeighborTiles result;
    for (size_t i = 0; i < ChunkMesh::NEIGHBOR_DEPENDENCY_OFFSETS.size(); ++i) {
        const auto& offset = ChunkMesh::NEIGHBOR_DEPENDENCY_OFFSETS[i];
        LodTileData tile;
        const int nx = cx + offset[0];
        const int nz = cz + offset[1];
        if (readTileFile(exactPath(root, nx, nz), {nx, nz, 0}, generator, tile,true))
            result[i].emplace(std::move(tile));
    }
    return result;
}

void overlayExactChunks(LodTileData& tile, const LodTileKey& key,
                        const std::filesystem::path& root,
                        const WorldGenerator& generator,
                        const std::vector<std::pair<int, int>>& exactChunks) {
    const int cellSize = 1 << key.level;
    const int originX = key.x * LodTileData::SIDE * cellSize;
    const int originZ = key.z * LodTileData::SIDE * cellSize;
    for (const auto& [cx, cz] : exactChunks) {
        LodTileData exact;
        if (!readTileFile(exactPath(root, cx, cz), {cx, cz, 0}, generator, exact,true))
            continue;
        const int chunkX = cx * Config::CHUNK_SIZE_X;
        const int chunkZ = cz * Config::CHUNK_SIZE_Z;
        const int firstX = std::max(0, floorDiv(chunkX - originX, cellSize));
        const int lastX = std::min(LodTileData::SIDE - 1,
            floorDiv(chunkX + Config::CHUNK_SIZE_X - 1 - originX, cellSize));
        const int firstZ = std::max(0, floorDiv(chunkZ - originZ, cellSize));
        const int lastZ = std::min(LodTileData::SIDE - 1,
            floorDiv(chunkZ + Config::CHUNK_SIZE_Z - 1 - originZ, cellSize));
        for (int tz = firstZ; tz <= lastZ; ++tz) {
            for (int tx = firstX; tx <= lastX; ++tx) {
                // Approximate cells are sampled at their world-space center.
                // Use the exact column at that same representative point;
                // selecting the highest column anywhere in the footprint
                // magnifies a one-block tree, shore, or edit across the whole
                // coarse cell and produces large checkerboard patches.
                const int sampleX = originX + tx * cellSize + cellSize / 2;
                const int sampleZ = originZ + tz * cellSize + cellSize / 2;
                const int localX = sampleX - chunkX;
                const int localZ = sampleZ - chunkZ;
                if (localX >= 0 && localX < Config::CHUNK_SIZE_X &&
                    localZ >= 0 && localZ < Config::CHUNK_SIZE_Z)
                    refineLodColumn(tile.at(tx, tz),
                        exact.at(localX, localZ), cellSize, generator.content());
            }
        }
    }
}

} // namespace LodDetail

size_t LodTileData::memoryBytes() const {
    size_t bytes = sizeof(*this);
    for (const LodColumn& column : columns)
        bytes += column.spans.capacity() * sizeof(LodSpan);
    return bytes;
}

std::vector<uint8_t> encodeLodTilePayload(const LodTileData& tile) {
    return encodeTile(tile);
}

bool decodeLodTilePayload(const std::vector<uint8_t>& payload,
                          LodTileData& tile) {
    return decodeTile(payload, tile, Plugins::content());
}
