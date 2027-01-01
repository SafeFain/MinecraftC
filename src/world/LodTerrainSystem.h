#pragma once
#include <functional>

#include "threading/TaskGroup.h"

#include "world/Block.h"
#include "world/ChunkMesh.h"
#include "world/LodSettings.h"
#include "world/LodTileKey.h"

#include <array>
#include <atomic>
#include <cstdint>
#include <deque>
#include <filesystem>
#include <memory>
#include <map>
#include <mutex>
#include <optional>
#include <set>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include <glm/glm.hpp>

class Chunk;
class IChunkMeshDevice;
class IWorldStorage;
class ThreadPool;
class WorldGenerator;

struct LodSpan {
    int16_t bottom = 0;
    int16_t top = 0;
    BlockId block = BlockId::AIR;
};

struct LodColumn {
    std::vector<LodSpan> spans;
    bool exact = false;
};

struct LodTileData {
    static constexpr int SIDE = 16;
    std::array<LodColumn, SIDE * SIDE> columns;

    LodColumn& at(int x, int z) { return columns[x + z * SIDE]; }
    const LodColumn& at(int x, int z) const { return columns[x + z * SIDE]; }
    size_t memoryBytes() const;
};

// Level-zero tiles align exactly with chunks.  Optional neighboring exact
// tiles provide the one-voxel horizontal ring required by the normal chunk
// mesher without making LOD tiles own or retain adjacent data.
using LodExactNeighborTiles =
    std::array<std::optional<LodTileData>, ChunkMesh::NEIGHBOR_DEPENDENCY_OFFSETS.size()>;
using LodNeighborEdges = std::array<std::array<LodColumn, LodTileData::SIDE>, 4>;

struct LodRenderSubmission {
    const ChunkMesh* mesh = nullptr;
    glm::mat4 model{1.0f};
    // xz: tile origin modulo the largest transition grid; y/w: grid sizes.
    glm::vec4 worldOriginAndGrids{0.0f};
    int tileSize = 16;
    float minimumDistance = 0.0f;
    float maximumDistance = 0.0f;
    float distance2 = 0.0f;
};

LodTileData buildApproximateLodTile(const WorldGenerator& generator,
                                    const LodTileKey& key);
LodNeighborEdges sampleApproximateLodNeighborEdges(const WorldGenerator&,const LodTileKey&);
LodTileData extractExactLodChunk(const std::vector<uint16_t>& blocks);
std::vector<uint8_t> encodeLodTilePayload(const LodTileData& tile);
bool decodeLodTilePayload(const std::vector<uint8_t>& payload,
                          LodTileData& tile);
void refineLodColumn(LodColumn& approximate, const LodColumn& exact,
                     int cellSize, const Plugins::ContentState& registry = Plugins::content());
ChunkMesh buildLodTileMesh(const LodTileData& data, int cellSize,
                           int maximumSpans,
                           const LodExactNeighborTiles* neighbors = nullptr,
                           const LodNeighborEdges* edges = nullptr,
                           bool sealTileEdges = false,bool skyLight = true,
                           const Plugins::ContentState& registry = Plugins::content());

class LodTerrainSystem {
    std::function<bool(const Chunk&)> m_nearMeshReady;
public:
    void setNearMeshReady(std::function<bool(const Chunk&)> ready) {
        m_nearMeshReady = std::move(ready);
    }
    LodTerrainSystem() = default;
    ~LodTerrainSystem();

    LodTerrainSystem(const LodTerrainSystem&) = delete;
    LodTerrainSystem& operator=(const LodTerrainSystem&) = delete;

    void waitForTasks() { m_requests.tasks.wait(); }
    void setThreadPool(ThreadPool* pool) {
        if (m_threadPool != pool) waitForTasks();
        m_threadPool = pool;
    }
    void setSaveStore(IWorldStorage* store);
    void setTransientCacheRoot(const std::filesystem::path& root);
    void reset(WorldGenerator* generator);
    void configure(const LodSettings& settings);
    void update(const glm::dvec3& playerPosition, int nearDistanceChunks,
                const std::vector<Chunk*>& activeChunks,
                bool allowRefinements = true);
    void processCompleted(IChunkMeshDevice* renderer,
                          bool allowRefinements = true);
    void releaseGpuMeshes(bool retainCpuGeometry = false);

    const std::vector<LodRenderSubmission>& submissions() const {
        return m_submissions;
    }
    bool enabled() const { return m_settings.enabled; }
    int distanceChunks() const { return m_settings.distanceChunks; }
    size_t residentCpuBytes() const { return m_cpuBytes; }
    size_t residentGpuBytes() const { return m_gpuBytes; }
    size_t residentTileCount() const;
    bool coverageReady() const;
    float coverageFraction() const;
    size_t residentTileCountAtLevel(uint8_t level) const;
    int tasksInFlight() const { return m_requests.tasksInFlight.load(); }
    size_t selectedTileCount() const { return m_desired.size(); }
    size_t selectedTileCountAtLevel(uint8_t level) const;
    bool isTileSelected(const LodTileKey& key) const;
    std::vector<LodTileKey> selectedTiles() const;
    void applyReplicaColumns(const LodTileKey& key, uint64_t revision, const LodTileData& data);
    void clearReplicaColumns();
    bool hasExactChunk(int cx, int cz) const;
    float selectedMinimumDistanceAtLevel(uint8_t level) const;
    float selectedMaximumDistance() const;

private:
    struct Request {
        LodTileKey key;
        float minimumDistance = 0.0f;
        float maximumDistance = 0.0f;
        float distance2 = 0.0f;
        float minimumGrid = 0.0f;
        float maximumGrid = 0.0f;
    };
    struct Tile {
        LodTileKey key;
        LodTileData data;
        ChunkMesh mesh;
        std::optional<LodTileData> pendingData;
        std::optional<ChunkMesh> pendingMesh;
        // A generated tile may legitimately contain no geometry (notably a
        // Heaven void tile), so mesh.empty() cannot represent completion.
        bool resident = false;
        bool queued = false;
        bool dirty = false;
        size_t gpuBytes = 0;
        uint64_t sourceRevision = 0;
        float minimumDistance = 0.0f;
        float maximumDistance = 0.0f;
        float distance2 = 0.0f;
    };
    struct Completion {
        LodTileKey key;
        uint64_t epoch = 0;
        LodTileData data;
        ChunkMesh mesh;
        bool success = true;
        uint64_t sourceRevision = 0;
    };
    struct ExactCompletion {
        int cx = 0;
        int cz = 0;
        uint64_t revision = 0;
        bool persisted = false;
    };

    struct ReplicaColumns { uint64_t revision = 0; LodTileData data; };
    std::unordered_map<LodTileKey, ReplicaColumns, LodTileKeyHash> m_replicaColumns;
    size_t m_replicaBytes = 0;
    struct RequestQueue {
        TaskGroup tasks;
        std::atomic<int> tasksInFlight{0};
        uint64_t epoch = 1;
        std::mutex completionMutex;
        std::deque<Completion> completions;
        std::deque<ExactCompletion> exactCompletions;
        uint8_t nextRequestLevel = 0;
    };
    RequestQueue m_requests;
    LodSettings m_settings;
    ThreadPool* m_threadPool = nullptr;
    IWorldStorage* m_saveStore = nullptr;
    WorldGenerator* m_generator = nullptr;
    IChunkMeshDevice* m_renderer = nullptr;
    std::filesystem::path m_cacheRoot;
    std::unordered_map<LodTileKey, std::unique_ptr<Tile>, LodTileKeyHash> m_tiles;
    std::vector<Request> m_desired;
    std::vector<LodRenderSubmission> m_submissions;
    std::unordered_map<uint64_t, uint64_t> m_exactRevisions;
    std::map<int, std::set<int>> m_exactColumnsByX;
    std::filesystem::path m_scannedCacheRoot;
    // Level-zero LOD remains behind near chunks until their replacement mesh
    // is actually renderable. This set tracks only that transient fallback.
    std::unordered_set<uint64_t> m_nearFallbackChunks;
    int m_centerChunkX = 0;
    int m_centerChunkZ = 0;
    int m_nearDistanceChunks = 8;
    glm::dvec3 m_playerPosition{0.0};
    bool m_selectionDirty = true;
    size_t m_cpuBytes = 0;
    size_t m_gpuBytes = 0;

    static std::vector<Request> selectTiles(const LodSettings& settings,
        int centerX, int centerZ, int nearDistance, const std::unordered_set<uint64_t>& fallback);
    void rebuildSelection();
    void enqueueRequests(bool allowRefinements = true);
    void observeExactChunks(const std::vector<Chunk*>& activeChunks);
    void rebuildSubmissions();
    void invalidateTilesForChunk(int cx, int cz);
    void invalidateTile(Tile& tile);
    void scanExactCache();
    std::vector<std::pair<int, int>> exactChunksForTile(
        const LodTileKey& key) const;
    static uint64_t packedChunkKey(int cx, int cz);
};
