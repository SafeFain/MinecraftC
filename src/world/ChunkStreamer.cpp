#include "world/ChunkStreamer.h"

#include <stdexcept>
#include <set>
#include <tuple>

#if !defined(MINECRAFTC_USE_NAMED_MODULES)
#include "core/RuntimeClock.h"
#endif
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

#if defined(MINECRAFTC_USE_NAMED_MODULES)
import minecraftc.core.runtime_clock;
#endif

ChunkStreamer::~ChunkStreamer() {
    // Cache writes contain only deterministic, recoverable terrain, but a
    // normal world switch should still finish them before the SaveStore is
    // detached.  Generation workers are drained by the existing session
    // shutdown path.
    drainCacheWrites();
}

void ChunkStreamer::clear() {
    drainCacheWrites();
    m_simulationDistance=-1;
    m_simulationSet.clear();
    m_interest.guests.clear();
    m_interest.changed = false;
    m_firstUpdate = true;
    m_chunksPerFrame = 16;
    m_streamCenterChunkX = std::numeric_limits<int>::max();
    m_streamCenterChunkZ = std::numeric_limits<int>::max();
    m_streamRenderDistance = -1;
    m_desiredChunks.clear();
    m_desiredChunkSet.clear();
    m_visibleChunkSet.clear();
    m_visibleChunkCount = 0;
    m_streamCursor = 0;
    m_visibleChunksVisited = 0;
    m_streamCleanupPending = false;
    m_pendingBlocks.clear();
    m_warmChunkSet.clear();
    m_boundaryLightingChunks.clear();
    m_warmChunkOrder.clear();
    m_cache.clear();
    m_generation.clear();
    ++m_streamEpoch;
    ++m_streamingRevision;
}

void ChunkStreamer::processCompletedGenerations(bool rebuildLightingNow,
                                                double mainThreadBudgetMs) {
    processCacheCompletions();
    processCacheWriteCompletions();
    // Apply pending tree leaves for chunks that have finished generating
    std::vector<glm::ivec3> fluidSeeds;
    std::deque<std::pair<int, int>> completed;
    {
        std::lock_guard lock(m_generation.mutex);
        if(m_generation.error)std::rethrow_exception(m_generation.error);
        completed.swap(m_generation.ready);
    }
    std::unordered_set<uint64_t> completedKeys;
    std::vector<std::pair<int, int>> uniqueCompleted;
    uniqueCompleted.reserve(completed.size());
    for (const auto& key : completed) {
        if (completedKeys.insert(packedChunkKey(key.first, key.second)).second)
            uniqueCompleted.push_back(key);
    }
    std::sort(uniqueCompleted.begin(),uniqueCompleted.end());
    bool generationStateChanged = false;
    bool budgetExhausted = false;
    RuntimeClock budgetClock;
    const auto budgetStart = budgetClock.now();
    const double effectiveBudgetMs = rebuildLightingNow ? mainThreadBudgetMs : 0.0;
    size_t processedCount = 0;
    m_chunks.withUnique([&](ChunkStore& store) {
        // Persisted edits are always fluid wake-up sources at chunk load time.
        // AIR edits are retained because they can expose a natural fluid
        // across the newly available seam.
        auto collectFluidSeeds = [&](int cx, int cz, int edgeX, int edgeZ) {
            const Chunk* source = store.findUnlocked(cx, cz);
            if (source == nullptr || !source->generated.load()) return;
            m_world.forEachOverrideInChunkUnlocked(
                cx, cz, [&](uint32_t index, BlockId block) {
                    int x = 0, z = 0, y = 0;
                    decodeChunkIndex(index, x, z, y);
                    if (edgeX >= 0 && x != edgeX) return;
                    if (edgeZ >= 0 && z != edgeZ) return;
                    // Ordinary solid edits do not create a new flow source.
                    if (!isFluid(block) && block != BlockId::AIR) return;
                    fluidSeeds.push_back({
                        cx * Config::CHUNK_SIZE_X + x, y,
                        cz * Config::CHUNK_SIZE_Z + z});
                });
        };
        // Generated fluids are terrain, but their exposed surface cells must
        // still wake when a chunk is first attached.  Looking only at the
        // highest non-air cell of each column avoids the old 384-level seam
        // scan and avoids scheduling every submerged ocean cell.  Interior
        // cells are queued only when a local neighbor can receive a flow;
        // every edge fluid is queued so a later neighbor can continue a
        // waterfall across the seam.
        auto collectGeneratedFluidSeeds = [&](int cx, int cz,
                                               int edgeX, int edgeZ) {
            const Chunk* source = store.findUnlocked(cx, cz);
            if (source == nullptr || !source->generated.load()) return;
            const bool edgeScan = edgeX >= 0 || edgeZ >= 0;
            for (int z = 0; z < Config::CHUNK_SIZE_Z; ++z) {
                if (edgeZ >= 0 && z != edgeZ) continue;
                for (int x = 0; x < Config::CHUNK_SIZE_X; ++x) {
                    if (edgeX >= 0 && x != edgeX) continue;
                    const int y = source->getColumnMaxY(x, z);
                    if (!Config::isValidWorldY(y)) continue;
                    const BlockId block = source->getBlock(x, y, z);
                    const auto state = decodeFluidState(block);
                    if (!state.has_value()) continue;

                    bool wake = edgeScan || x == 0 ||
                        x == Config::CHUNK_SIZE_X - 1 || z == 0 ||
                        z == Config::CHUNK_SIZE_Z - 1;
                    const uint8_t amount = state->falling
                        ? static_cast<uint8_t>(8) : state->amount;
                    if (!wake) {
                        for (const glm::ivec3& offset :
                             FLUID_HORIZONTAL_OFFSETS) {
                            const int nx = x + offset.x;
                            const int nz = z + offset.z;
                            if (nx < 0 || nx >= Config::CHUNK_SIZE_X ||
                                nz < 0 || nz >= Config::CHUNK_SIZE_Z)
                                continue;
                            if (fluidCanReceiveAmount(
                                    source->getBlock(nx, y, nz),
                                    state->lava, amount, state->falling, m_generator.content())) {
                                wake = true;
                                break;
                            }
                        }
                    }
                    if (!wake && y > Config::WORLD_MIN_Y &&
                        fluidCanReceiveAmount(
                            source->getBlock(x, y - 1, z), state->lava, 8,
                            true, m_generator.content())) {
                        wake = true;
                    }
                    if (wake) {
                        fluidSeeds.push_back({
                            cx * Config::CHUNK_SIZE_X + x, y,
                            cz * Config::CHUNK_SIZE_Z + z});
                    }
                }
            }
        };
        for (; processedCount < uniqueCompleted.size(); ++processedCount) {
            if (effectiveBudgetMs > 0.0 &&
                RuntimeClock::seconds(RuntimeClock::elapsed(
                    budgetStart, budgetClock.now())) * 1000.0 >= effectiveBudgetMs) {
                budgetExhausted = true;
                break;
            }
            const auto& key = uniqueCompleted[processedCount];
            Chunk* chunk = store.findUnlocked(key.first, key.second);
            if (chunk == nullptr) continue;
            if (!chunk->generated.load()) continue;
            const bool firstApply =
                !m_world.overridesAppliedUnlocked(key.first, key.second);
            if(firstApply) {
                const auto& structures=chunk->pluginStructures;
                auto& pending=m_pendingBlocks[key];pending.insert(pending.end(),structures.begin(),structures.end());
            }
            const bool pendingChanged = applyPendingBlocksUnlocked(
                key.first, key.second, store);
            if (!firstApply && !pendingChanged) continue;
            if (firstApply)
                chunk->captureBaseSnapshot();
            if (chunk->hasBaseSnapshot())
                queueBaseCacheWriteUnlocked(chunk);
            if (firstApply) {
                m_world.applySavedChunkDataUnlocked(key.first, key.second);
            }
            m_world.scheduleLoadedTorchesUnlocked(*chunk);
            if (firstApply) {
                generationStateChanged = true;
                m_world.markStreamingLightDirty();
                // Existing meshes may have sampled this not-yet-generated
                // chunk as air with zero light.  Invalidate the complete
                // one-voxel dependency footprint, including diagonals used by
                // corner AO and smooth lighting.
                for (const auto& offset :
                     ChunkCoordinates::NEIGHBOR_DEPENDENCY_OFFSETS) {
                    Chunk* neighbor = store.findUnlocked(
                        key.first + offset[0], key.second + offset[1]);
                    if (neighbor != nullptr && neighbor->generated.load()) {
                        neighbor->markDirty();
                    }
                }
                // Wake every persisted edit in the newly generated chunk,
                // plus only the facing edge edits in its already-generated
                // neighbors.  An AIR edit is intentionally included: it can
                // expose a natural fluid on the other side of the seam.
                collectFluidSeeds(key.first, key.second, -1, -1);
                collectFluidSeeds(key.first - 1, key.second,
                                  Config::CHUNK_SIZE_X - 1, -1);
                collectFluidSeeds(key.first + 1, key.second, 0, -1);
                collectFluidSeeds(key.first, key.second - 1,
                                  -1, Config::CHUNK_SIZE_Z - 1);
                collectFluidSeeds(key.first, key.second + 1, -1, 0);

                // Re-activate exposed natural surface fluids without
                // inspecting every block in the 384-high boundary strips.
                collectGeneratedFluidSeeds(key.first, key.second, -1, -1);
                collectGeneratedFluidSeeds(key.first - 1, key.second,
                                           Config::CHUNK_SIZE_X - 1, -1);
                collectGeneratedFluidSeeds(key.first + 1, key.second, 0, -1);
                collectGeneratedFluidSeeds(key.first, key.second - 1,
                                           -1, Config::CHUNK_SIZE_Z - 1);
                collectGeneratedFluidSeeds(key.first, key.second + 1, -1, 0);
            } else if (pendingChanged) {
                generationStateChanged = true;
                m_world.markStreamingLightDirty();
                for (const auto& offset :
                     ChunkCoordinates::NEIGHBOR_DEPENDENCY_OFFSETS) {
                    Chunk* neighbor = store.findUnlocked(
                        key.first + offset[0], key.second + offset[1]);
                    if (neighbor != nullptr && neighbor->generated.load())
                        neighbor->markDirty();
                }
            }
            chunk->lifecycle = Chunk::LifecycleState::BoundaryLighting;
            m_boundaryLightingChunks.insert(
                packedChunkKey(key.first, key.second));
        }
    });
    // A loading-budget cutoff must not discard the untouched completion
    // tail. Those chunks still need saved edits, lighting initialization and
    // the lifecycle handoff before they can ever become mesh candidates.
    if (budgetExhausted) {
        std::lock_guard lock(m_generation.mutex);
        for (size_t i = processedCount; i < uniqueCompleted.size(); ++i)
            m_generation.ready.push_back(uniqueCompleted[i]);
    }
    if (generationStateChanged) ++m_streamingRevision;
    std::sort(fluidSeeds.begin(),fluidSeeds.end(),[](const auto& a,const auto& b) {
        return std::tie(a.x,a.y,a.z)<std::tie(b.x,b.y,b.z);
    });
    fluidSeeds.erase(std::unique(fluidSeeds.begin(),fluidSeeds.end()),fluidSeeds.end());
    for (const glm::ivec3& position : fluidSeeds)
        m_world.scheduleStreamingFluid(position);
    if (rebuildLightingNow && !budgetExhausted) {
        {
            Perf::Scope trace{"stream.lighting"};
            m_world.rebuildStreamingLightingIfDirty();
        }
        m_chunks.withUnique([&](ChunkStore& store) {
            for (const uint64_t packed : m_boundaryLightingChunks) {
                const int cx = static_cast<int>(static_cast<int32_t>(packed >> 32));
                const int cz = static_cast<int>(static_cast<int32_t>(packed & 0xffffffffu));
                Chunk* chunk = store.findUnlocked(cx, cz);
                if (chunk != nullptr && chunk->generated.load() &&
                    chunk->lightingInitialized.load() &&
                    chunk->lifecycle.load() != Chunk::LifecycleState::Renderable)
                    chunk->lifecycle = Chunk::LifecycleState::WaitingForMesh;
            }
        });
        m_boundaryLightingChunks.clear();
    }
}

StreamingProgress ChunkStreamer::generationProgress() const {
    StreamingProgress progress;
    m_chunks.withShared([&](ChunkStore& store) {
        progress.total = m_visibleChunkCount;
        for (const auto& key : m_desiredChunks) {
            if (!m_visibleChunkSet.count(packedChunkKey(key.first, key.second))) continue;
            const Chunk* chunk = store.findUnlocked(key.first, key.second);
            // Progress reports worker output. Activation also needs the
            // main-thread handoff, checked separately via World::chunkState.
            if (chunk != nullptr && chunk->generated.load()) {
                ++progress.completed;
                if (chunk->cacheHit.load()) ++progress.cacheHits;
                if (!chunk->cacheHit.load() && chunk->cacheChecked.load())
                    ++progress.cacheMisses;
                if (chunk->lightingInitialized.load()) ++progress.lightingReady;
                if (status(*chunk).ready) ++progress.meshReady;
                if (chunk->lifecycle.load() == Chunk::LifecycleState::Renderable)
                    ++progress.renderable;
            }
        }
    });
    return progress;
}

StreamingProgress ChunkStreamer::loadingProgress() const {
    StreamingProgress progress;
    m_chunks.withShared([&](ChunkStore& store) {
        progress.total = m_visibleChunkCount;
        for (const auto& key : m_desiredChunks) {
            if (!m_visibleChunkSet.count(packedChunkKey(key.first, key.second))) continue;
            const Chunk* chunk = store.findUnlocked(key.first, key.second);
            if (chunk == nullptr) continue;
            if (chunk->generated.load()) {
                if (chunk->cacheHit.load()) ++progress.cacheHits;
                if (!chunk->cacheHit.load() && chunk->cacheChecked.load())
                    ++progress.cacheMisses;
                if (chunk->lightingInitialized.load()) ++progress.lightingReady;
                if (status(*chunk).ready) ++progress.meshReady;
                if (chunk->lifecycle.load() == Chunk::LifecycleState::Renderable)
                    ++progress.renderable;
            }
            if (chunk->generated.load() && !chunk->isDirty() &&
                !status(*chunk).busy && !status(*chunk).ready) {
                ++progress.completed;
            }
        }
    });
    return progress;
}

void ChunkStreamer::waitForInitialGeneration(int maxWaitMs) {
    RuntimeClock clock; const auto start = clock.now();

    while (true) {
        // Check if all chunks are generated
        bool allGenerated = true;
        m_chunks.withShared([&](ChunkStore& store) {
            store.forEachSharedUnlocked([&](const Chunk* chunk) {
                if (chunk->cacheReadInProgress.load()) {
                    allGenerated = false;
                    return;
                }
                if (!chunk->generated.load() && !chunk->generationInProgress.load()) {
                    // Not generated and not being worked on — shouldn't happen
                    // if enqueue was called, but handle gracefully
                    allGenerated = false;
                    return;
                }
                if (chunk->generationInProgress.load()) {
                    allGenerated = false;
                    return;
                }
            });
        });

        if (allGenerated) break;

        const auto elapsed = RuntimeClock::milliseconds(
            RuntimeClock::elapsed(start, clock.now()));
        if (elapsed >= static_cast<uint64_t>(std::max(0, maxWaitMs))) break;

        // A small thread pool may deliberately keep one worker available for
        // the main thread. Feed the bounded generation window while waiting
        // so a target larger than that window is not left unscheduled.
        enqueueGeneration();

        // Yield to let worker threads run
        std::this_thread::sleep_for(std::chrono::microseconds(500));
    }
}

bool ChunkStreamer::applyPendingBlocksUnlocked(int cx, int cz,
                                               ChunkStore& store) {
    auto it = m_pendingBlocks.find({cx, cz});
    if (it == m_pendingBlocks.end()) return false;

    Chunk* chunk = store.findUnlocked(cx, cz);
    if (chunk == nullptr || !chunk->generated.load()) return false;
    std::vector<BlockEdit> writes;
    writes.reserve(it->second.size());
    std::vector<const RegionGenerationData::PendingBlock*> entities;
    std::map<uint32_t,BlockId> staged;
    std::set<uint32_t> decorated;
    // Delayed cross-region decorations must never overwrite a player edit
    // or revive a generated container that was removed after first publish.
    std::set<uint32_t> overrides;
    if(m_world.overridesAppliedUnlocked(cx,cz))
        m_world.forEachOverrideInChunkUnlocked(cx,cz,[&](uint32_t index,BlockId){overrides.insert(index);});
    for(const auto& b:m_generator.pluginModifierBlocks(chunk->worldX(),chunk->worldZ(),16,16,false))
        decorated.insert(static_cast<uint32_t>(b.x-chunk->worldX()+(b.z-chunk->worldZ())*16+Config::worldYToStorageY(b.y)*256));
    for(const auto& b:chunk->pluginStructures)decorated.insert(static_cast<uint32_t>(b.worldX-chunk->worldX()+(b.worldZ-chunk->worldZ())*16+Config::worldYToStorageY(b.worldY)*256));
    // Two passes make application order-independent: ordinary leaf
    // decorations first, then overwrite structure blocks unconditionally.
    // A structure can therefore clear AIR or cover leaves regardless of
    // which neighbor region finished generation first. Structure Chest and
    // Furnace blocks additionally register their runtime block entity here.
    for (int pass = 0; pass < 2; ++pass) {
        for (auto& pb : it->second) {
            if ((pass == 0) == pb.overwrite) continue;
            int lx = pb.worldX - chunk->worldX();
            int lz = pb.worldZ - chunk->worldZ();
            if (lx < 0 || lx >= 16 || lz < 0 || lz >= 16 ||
                !Config::isValidWorldY(pb.worldY))
                continue;
            // Final plugin decorations own these voxels, including AIR. Delayed
            // builtin structures must not change them or create stale containers.
            if(pb.structureKey.empty()&&decorated.count(static_cast<uint32_t>(lx+lz*16+Config::worldYToStorageY(pb.worldY)*256)))continue;
            const auto index=static_cast<uint32_t>(lx+lz*16+Config::worldYToStorageY(pb.worldY)*256);
            if(overrides.contains(index))continue;
            if(!pb.overwrite) {
                const auto previous=staged.find(index);
                const auto cur=previous!=staged.end()?previous->second:chunk->getBlock(lx,pb.worldY,lz);
                const bool leaf=cur==BlockId::LEAVES || cur==BlockId::BIRCH_LEAVES ||
                    cur==BlockId::SPRUCE_LEAVES || cur==BlockId::JUNGLE_LEAVES || cur==BlockId::ACACIA_LEAVES;
                if(cur!=BlockId::AIR && !leaf && cur!=BlockId::SNOW)continue;
            }
            staged[index]=pb.id;
            writes.push_back({{lx,pb.worldY,lz},pb.id});
            if(pb.needsBlockEntity)entities.push_back(&pb);
        }
    }
    const bool changed=chunk->installBlockBatch(BlockEditMode::Generation,writes);
    for(const auto* pb:entities) {
        const auto index=static_cast<uint32_t>(pb->worldX-chunk->worldX()+
            (pb->worldZ-chunk->worldZ())*16+Config::worldYToStorageY(pb->worldY)*256);
        if(staged.at(index)==pb->id)
            m_world.registerGeneratedBlockEntityUnlocked(cx,cz,index,pb->id,pb->lootProfile,pb->lootSeed,pb);
    }
    m_pendingBlocks.erase(it);
    return changed;
}
