#include "world/ChunkStreamer.h"

#include <stdexcept>
#include <set>
#include <tuple>

#include "world/WorldStorage.h"
#include "threading/ThreadPool.h"
#include "world/Chunk.h"
#include "world/ChunkCoordinates.h"
#include "world/ChunkStore.h"
#include "world/FluidLogic.h"
#include "world/WorldGenContext.h"
#include "world/WorldGenerator.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <thread>

void ChunkStreamer::enqueueGeneration(bool loading) {
    if (m_externalSnapshots) return;
    if (!m_threadPool) return;

    processCacheCompletions();
    processCacheWriteCompletions();
    enqueueCacheReads();

    const int boundedGenerationTasks = Config::chunkGenerationTasksInFlight(
        m_threadPool->threadCount(), loading);
    const int taskSlots = boundedGenerationTasks -
        m_generation.inFlight.load();
    if (taskSlots <= 0) return;

    std::vector<std::pair<int,int>> ungenerated;
    struct RegionTask {
        int originCX, originCZ;
        std::vector<Chunk*> chunks;  // row-major: [lcz * R + lcx]
    };
    std::vector<RegionTask> regions;
    std::unordered_set<uint64_t> available;
    std::unordered_set<uint64_t> visited;
    const int R = Config::REGION_SIZE_CHUNKS;  // 3
    const int PADDING = Config::REGION_PADDING;

    m_chunks.withShared([&](ChunkStore& store) {
        // Collect all ungenerated, not-in-progress chunk coords
        store.forEachUniqueUnlocked([&](Chunk* chunk) {
            if (chunk->cacheChecked.load() && !chunk->generated.load() &&
                !chunk->generationInProgress.load()) {
                ungenerated.push_back({chunk->cx, chunk->cz});
            }
        });
        if (ungenerated.empty()) return;
        std::sort(ungenerated.begin(), ungenerated.end(), [this](const auto& a, const auto& b) {
            const int da = m_interest.priorityDistance(a.first, a.second);
            const int db = m_interest.priorityDistance(b.first, b.second);
            return da != db ? da < db : a < b;
        });

        // Build a set for fast lookup
        for (auto& [cx, cz] : ungenerated) {
            available.insert(packedChunkKey(cx, cz));
        }

        // Greedy: try to form R×R regions from ungenerated chunks
        for (auto& [cx, cz] : ungenerated) {
            if (static_cast<int>(regions.size()) >= taskSlots) break;
            uint64_t key = packedChunkKey(cx, cz);
            if (visited.count(key)) continue;

            // Check if a full R×R region is available starting at (cx, cz)
            RegionTask region;
            region.originCX = cx;
            region.originCZ = cz;
            bool complete = true;

            for (int dcz = 0; dcz < R && complete; ++dcz) {
                for (int dcx = 0; dcx < R && complete; ++dcx) {
                    uint64_t nkey = packedChunkKey(cx + dcx, cz + dcz);
                    if (!available.count(nkey) || visited.count(nkey)) {
                        complete = false;
                        break;
                    }
                    // Get the chunk pointer
                    Chunk* chunk = store.findUnlocked(cx + dcx, cz + dcz);
                    if (chunk == nullptr) { complete = false; break; }
                    region.chunks.push_back(chunk);
                }
            }

            if (complete) {
                // Mark all chunks in region as visited and in-progress
                for (int dcz = 0; dcz < R; ++dcz) {
                    for (int dcx = 0; dcx < R; ++dcx) {
                        uint64_t nkey = packedChunkKey(cx + dcx, cz + dcz);
                        visited.insert(nkey);
                        store.findUnlocked(cx + dcx, cz + dcz)
                            ->generationInProgress = true;
                        store.findUnlocked(cx + dcx, cz + dcz)
                            ->lifecycle = Chunk::LifecycleState::Generating;
                    }
                }
                regions.push_back(std::move(region));
            }
        }
    });

    // Enqueue region tasks
    for (auto& reg : regions) {
        ChunkStreamer* streamerPtr = this;
        WorldGenerator* genPtr = &m_generator;
        int regionDistance2 = std::numeric_limits<int>::max();
        for (const Chunk* chunk : reg.chunks) {
            regionDistance2 = std::min(regionDistance2, m_interest.priorityDistance(chunk->cx, chunk->cz));
        }

        ++m_generation.inFlight;
        m_tasks.submit(*m_threadPool, [streamerPtr, genPtr, reg = std::move(reg), R, PADDING]() {
            Perf::Scope trace{"terrain.region"};
            struct Completion {
                std::atomic<int>& count;
                ~Completion() { --count; }
            } completion{streamerPtr->m_generation.inFlight};
            // Clone chunk pointers (non-const because we need to mutate)
            auto chunks = reg.chunks;

            std::vector<RegionGenerationData::PendingBlock> pendingOut;
            try {
                genPtr->generateRegion(reg.originCX, reg.originCZ, R, PADDING,
                                       chunks, pendingOut);
            } catch (...) {
                streamerPtr->m_generation.fail();
                return;
            }

            // Store pending blocks under the chunk mutex
            streamerPtr->m_chunks.withUnique([&](ChunkStore&) {
                for (auto& pb : pendingOut) {
                    int tcx = ChunkCoordinates::worldToChunkX(static_cast<double>(pb.worldX));
                    int tcz = ChunkCoordinates::worldToChunkZ(static_cast<double>(pb.worldZ));
                    streamerPtr->m_pendingBlocks[{tcx, tcz}].push_back(pb);
                }
            });
            for (const Chunk* chunk : reg.chunks) {
                if (chunk != nullptr)
                    streamerPtr->m_generation.push(chunk->cx, chunk->cz);
            }
            // A region can finish after one of its cross-region leaves' target
            // chunks was already published.  Requeue those targets so the
            // completion consumer applies the decoration without scanning all
            // resident chunks every frame.
            std::unordered_set<uint64_t> pendingTargets;
            for (const auto& pb : pendingOut) {
                const int tcx = ChunkCoordinates::worldToChunkX(static_cast<double>(pb.worldX));
                const int tcz = ChunkCoordinates::worldToChunkZ(static_cast<double>(pb.worldZ));
                pendingTargets.insert(streamerPtr->packedChunkKey(tcx, tcz));
            }
            for (const uint64_t packed : pendingTargets) {
                const int tcx = static_cast<int>(static_cast<int32_t>(packed >> 32));
                const int tcz = static_cast<int>(static_cast<int32_t>(packed & 0xffffffffu));
                streamerPtr->m_generation.push(tcx, tcz);
            }
        }, 1000000 - regionDistance2);
    }

    // Remaining ungenerated chunks (not part of any region) — legacy singleton path
    int scheduledTasks = static_cast<int>(regions.size());
    m_chunks.withShared([&](ChunkStore& store) {
        for (auto& [cx, cz] : ungenerated) {
            if (scheduledTasks >= taskSlots) break;
            uint64_t key = packedChunkKey(cx, cz);
            if (visited.count(key)) continue;

            Chunk* chunkPtr = store.findUnlocked(cx, cz);
            if (chunkPtr == nullptr) continue;
            if (chunkPtr->generated.load() || chunkPtr->generationInProgress.load()) continue;

            chunkPtr->generationInProgress = true;
            chunkPtr->lifecycle = Chunk::LifecycleState::Generating;
            visited.insert(key);

            WorldGenerator* genPtr = &m_generator;

            // Legacy neighborQuery for singleton chunks
            auto neighborQuery = [this, genPtr](int wx, int wz) -> std::optional<HeightBiome> {
                int ncx = ChunkCoordinates::worldToChunkX(static_cast<double>(wx));
                int ncz = ChunkCoordinates::worldToChunkZ(static_cast<double>(wz));
                bool available = false;
                m_chunks.withShared([&](ChunkStore& store) {
                    const Chunk* neighbor = store.findUnlocked(ncx, ncz);
                    available = neighbor != nullptr && neighbor->generated.load();
                });
                if (!available) return std::nullopt;
                return genPtr->queryHeightBiome(wx, wz);
            };

            auto blockSetter = [this](int wx, int wy, int wz, BlockId id) {
                if (!Config::isValidWorldY(wy)) return;
                int bsx = ChunkCoordinates::worldToChunkX(static_cast<double>(wx));
                int bsz = ChunkCoordinates::worldToChunkZ(static_cast<double>(wz));
                // A generator may finish after its target was published.
                // Only the completion consumer can modify a resident chunk.
                m_chunks.withUnique([&](ChunkStore&) {
                    m_pendingBlocks[{bsx,bsz}].push_back({wx,wy,wz,id});
                });
                m_generation.push(bsx,bsz);
            };

            // Structure blocks overwrite whatever the target chunk holds.
            // They always travel through the pending channel so application
            // stays order-independent across neighbor regions and can also
            // register Chest/Furnace block entities for world-generated work
            // blocks. The completion queue makes the target chunk's
            // completion consumer apply (and register) them promptly.
            auto structureSetter = [this](int wx, int wy, int wz, BlockId id,
                                           StructureLootProfile lootProfile,
                                           uint64_t lootSeed) {
                if (!Config::isValidWorldY(wy)) return;
                int bsx = ChunkCoordinates::worldToChunkX(static_cast<double>(wx));
                int bsz = ChunkCoordinates::worldToChunkZ(static_cast<double>(wz));
                const bool needsEntity =
                    id == BlockId::CHEST || id == BlockId::FURNACE;
                m_chunks.withUnique([&](ChunkStore&) {
                    m_pendingBlocks[{bsx, bsz}].push_back(
                        {wx, wy, wz, id, true, needsEntity,
                         id == BlockId::CHEST ? lootProfile
                                              : StructureLootProfile::None,
                         lootSeed});
                });
                m_generation.push(bsx, bsz);
            };

            ChunkStreamer* streamerPtr = this;
            ++m_generation.inFlight;
            ++scheduledTasks;
            const int distance2 = m_interest.priorityDistance(cx, cz);
            m_tasks.submit(*m_threadPool, [streamerPtr, chunkPtr, genPtr, neighborQuery, blockSetter, structureSetter]() {
                Perf::Scope trace{"terrain.chunk"};
                struct Completion {
                    std::atomic<int>& count;
                    ~Completion() { --count; }
                } completion{streamerPtr->m_generation.inFlight};
                try {
                    genPtr->generate(*chunkPtr, neighborQuery, blockSetter,structureSetter);
                } catch (...) {
                    streamerPtr->m_generation.fail();
                    return;
                }
                chunkPtr->generated = true;
                chunkPtr->generationInProgress = false;
                streamerPtr->m_generation.push(chunkPtr->cx, chunkPtr->cz);
            }, 1000000 - distance2);
        }
    });
}
