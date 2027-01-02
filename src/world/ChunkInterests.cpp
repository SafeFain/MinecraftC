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

void ChunkStreamer::InterestPolicy::set(std::vector<StreamingInterest> interests) {
    // Portal staging retains all eight actors plus one temporary landing area.
    // Generation/upload windows remain independently bounded.
    if (interests.size() > 9) throw std::invalid_argument("Too many guest streaming interests");
    for (const auto& interest : interests) {
        if (interest.radius < 2 || interest.radius > 16 ||
            std::abs(static_cast<int64_t>(interest.chunkX)) > 1875000 ||
            std::abs(static_cast<int64_t>(interest.chunkZ)) > 1875000)
            throw std::invalid_argument("Invalid guest streaming interest");
    }
    std::sort(interests.begin(), interests.end(), [](const auto& a, const auto& b) {
        return std::tie(a.chunkX, a.chunkZ, a.radius) < std::tie(b.chunkX, b.chunkZ, b.radius);
    });
    interests.erase(std::unique(interests.begin(), interests.end()), interests.end());
    if (interests != guests) {
        guests = std::move(interests);
        changed = true;
    }
}

int ChunkStreamer::InterestPolicy::priorityDistance(int chunkX, int chunkZ) const {
    const auto distance = [chunkX, chunkZ](int centerX, int centerZ) {
        const int64_t dx = static_cast<int64_t>(chunkX) - centerX;
        const int64_t dz = static_cast<int64_t>(chunkZ) - centerZ;
        return dx * dx + dz * dz;
    };
    int64_t result = distance(centerX, centerZ);
    for (const auto& interest : guests)
        result = std::min(result, distance(interest.chunkX, interest.chunkZ));
    // Worker priority is a signed int; clamp rather than overflowing when
    // players explore distant areas of the same world.
    return static_cast<int>(std::min<int64_t>(result, 100000000));
}

void ChunkStreamer::update(const glm::dvec3& playerPos, int loadBudgetOverride,
                           const glm::dvec3& playerVelocity,int simulationDistance) {
    if(simulationDistance < -1 || simulationDistance > 16)
        throw std::invalid_argument("Invalid simulation distance");
    const int renderDistance = this->renderDistance();
    int pcx = ChunkCoordinates::worldToChunkX(playerPos.x);
    int pcz = ChunkCoordinates::worldToChunkZ(playerPos.z);
    m_interest.centerX = pcx;
    m_interest.centerZ = pcz;

    // Mounts and other externally driven motion can have zero velocity.
    // Keep the last heading between simulation ticks, but never infer a
    // direction from a teleport or the initial spawn.
    const glm::dvec2 position(playerPos.x, playerPos.z);
    const glm::dvec2 delta = position - m_lastHorizontal;
    m_lastHorizontal = position;
    glm::ivec2 step(0);
    if (m_localRenderEnabled && !m_externalSnapshots && simulationDistance > 0) {
        glm::dvec2 movement(playerVelocity.x, playerVelocity.z);
        if (glm::length(movement) <= 0.25 && m_streamRenderDistance >= 0) {
            if (glm::length(delta) < 0.001) step = m_prefetchStep;
            else if (glm::length(delta) <= Config::CHUNK_SIZE_X) movement = delta;
        }
        if (glm::length(movement) > 0.001) {
            const glm::dvec2 direction = glm::normalize(movement);
            const auto axis = [](double d) { return d > 0.35 ? 1 : d < -0.35 ? -1 : 0; };
            step = {axis(direction.x), axis(direction.y)};
        }
    }
    const bool targetChanged = step != m_prefetchStep || pcx != m_streamCenterChunkX ||
        pcz != m_streamCenterChunkZ ||
        renderDistance != m_streamRenderDistance || simulationDistance!=m_simulationDistance ||
        m_interest.changed;
    if (targetChanged) {
        m_interest.changed = false;
        m_prefetchStep = step;
        m_streamCenterChunkX = pcx;
        m_streamCenterChunkZ = pcz;
        m_streamRenderDistance = renderDistance;
        m_desiredChunks.clear();
        m_desiredChunkSet.clear();
        m_visibleChunkCount = 0;
        m_visibleChunkSet.clear();
        const int r2 = renderDistance * renderDistance;
        if (m_localRenderEnabled)
        for (int dx = -renderDistance; dx <= renderDistance; ++dx) {
            for (int dz = -renderDistance; dz <= renderDistance; ++dz) {
                if (dx * dx + dz * dz > r2) continue;
                const int cx = pcx + dx;
                const int cz = pcz + dz;
                m_desiredChunks.emplace_back(cx, cz);
                m_desiredChunkSet.insert(packedChunkKey(cx, cz));
                m_visibleChunkSet.insert(packedChunkKey(cx, cz));
            }
        }
        m_visibleChunkCount = m_desiredChunks.size();
        for (const auto& interest : m_interest.guests) {
            for (int dx = -interest.radius; dx <= interest.radius; ++dx) {
                for (int dz = -interest.radius; dz <= interest.radius; ++dz) {
                    if (dx * dx + dz * dz > interest.radius * interest.radius) continue;
                    const int cx = interest.chunkX + dx, cz = interest.chunkZ + dz;
                    if (m_desiredChunkSet.insert(packedChunkKey(cx, cz)).second)
                        m_desiredChunks.emplace_back(cx, cz);
                }
            }
        }
        // The bounded stream covers the union. Visible-only chunks never
        // become simulated just because a display or client sees farther.
        m_simulationDistance=simulationDistance;
        m_simulationSet.clear();
        if(simulationDistance>=0) {
            const auto include=[&](int x,int z) {
                for(int dx=-simulationDistance;dx<=simulationDistance;++dx)
                    for(int dz=-simulationDistance;dz<=simulationDistance;++dz) {
                        if(dx*dx+dz*dz>simulationDistance*simulationDistance)continue;
                        const auto key=packedChunkKey(x+dx,z+dz);
                        m_simulationSet.insert(key);
                        if(m_desiredChunkSet.insert(key).second)
                            m_desiredChunks.emplace_back(x+dx,z+dz);
                    }
            };
            if(m_localRenderEnabled)include(pcx,pcz);
            for(const auto& interest:m_interest.guests)
                include(interest.chunkX,interest.chunkZ);
        }
        std::sort(m_desiredChunks.begin(), m_desiredChunks.end(),
            [this](const auto& a, const auto& b) {
                const int da = m_interest.priorityDistance(a.first, a.second);
                const int db = m_interest.priorityDistance(b.first, b.second);
                return da != db ? da < db : a < b;
            });

        // Append only the new frontier after the required targets. At a
        // diagonal either axis can cross first. These chunks never enter
        // the simulation set or contribute to visible loading progress.
        const auto prefetch = [&](int sx, int sz) {
            if (sx == 0 && sz == 0) return;
            const int radius = simulationDistance;
            for (int dx = -radius; dx <= radius; ++dx) {
                for (int dz = -radius; dz <= radius; ++dz) {
                    if (dx * dx + dz * dz > radius * radius) continue;
                    const int x = dx + sx, z = dz + sz;
                    if (x * x + z * z <= radius * radius) continue;
                    if (m_desiredChunkSet.insert(packedChunkKey(pcx + x, pcz + z)).second)
                        m_desiredChunks.emplace_back(pcx + x, pcz + z);
                }
            }
        };
        prefetch(step.x, step.y);
        if (step.x && step.y) {
            prefetch(step.x, 0);
            prefetch(0, step.y);
        }
        m_streamCursor = 0;
        m_visibleChunksVisited = 0;
        m_streamCleanupPending = true;
        ++m_streamEpoch;
    }

    bool activeChanged = targetChanged;
    if (m_streamCleanupPending) {
        // A durable save can consume the whole streaming slice. Finish that
        // retirement atomically, then yield before starting another one.
        // Keep the full count budget for large backlogs and loading screens.
        const bool timeSliced = simulationDistance >= 0 && loadBudgetOverride == 0 &&
            m_chunks.size() <= m_desiredChunks.size() + m_warmChunkSet.size() +
                               Config::CHUNK_WARM_CACHE_LIMIT;
        const auto deadline = std::chrono::steady_clock::now() +
            std::chrono::duration<double, std::milli>(Config::STREAMING_MAIN_BUDGET_MS);
        bool exhausted = false;
        const auto retire = [&](Chunk& chunk, bool warm) {
            m_world.retireChunkUnlocked(chunk, warm);
            exhausted = timeSliced && std::chrono::steady_clock::now() >= deadline;
        };
        m_chunks.withUnique([&](ChunkStore& store) {
            std::vector<std::pair<int,int>> toRemove;
            toRemove.reserve(Config::CHUNK_UNLOADS_PER_FRAME);
            int warmRetirements = 0;
            bool cleanupRemaining = false;
            store.forEachUniqueUnlocked([&](Chunk* chunk) {
                const std::pair<int,int> key{chunk->cx, chunk->cz};
                if (m_desiredChunkSet.count(
                        packedChunkKey(key.first, key.second)) != 0)
                    return;
                if (m_warmChunkSet.count(packedChunkKey(key.first, key.second)) != 0)
                    return;
                if (exhausted) { cleanupRemaining = true; return; }
                if(m_world.chunkPinned(key.first,key.second)) {cleanupRemaining=true;return;}
                if (status(*chunk).busy ||
                    chunk->generationInProgress.load() ||
                    chunk->cacheReadInProgress.load() ||
                    chunk->baseCacheInProgress.load())
                    cleanupRemaining = true;
                else if (const bool warmEligible = chunk->generated.load() &&
                         std::abs(key.first - pcx) <= renderDistance + 2 &&
                         std::abs(key.second - pcz) <= renderDistance + 2 &&
                         static_cast<int>(m_warmChunkOrder.size()) <
                             Config::CHUNK_WARM_CACHE_LIMIT;
                         warmEligible && warmRetirements +
                             static_cast<int>(toRemove.size()) <
                                 Config::CHUNK_UNLOADS_PER_FRAME) {
                    // Keep a small CPU-only hysteresis ring for short
                    // backtracks.  GPU handles are released, and the dirty
                    // flag causes a safe rebuild when the chunk is promoted.
                    retire(*chunk, true);
                    const uint64_t packed = packedChunkKey(key.first, key.second);
                    m_warmChunkSet.insert(packed);
                    m_warmChunkOrder.push_back(key);
                    ++warmRetirements;
                    activeChanged = true;
                }
                else if (warmEligible) {
                    cleanupRemaining = true;
                }
                else if (warmRetirements + static_cast<int>(toRemove.size()) <
                         Config::CHUNK_UNLOADS_PER_FRAME)
                    toRemove.push_back(key);
                else
                    cleanupRemaining = true;
            });
            for (const auto& key : toRemove) {
                if (exhausted) { cleanupRemaining = true; break; }
                Chunk* chunk = store.findUnlocked(key.first, key.second);
                if (chunk == nullptr) continue;
                // Retained chunks keep their derived light. Unloading an
                // out-of-range neighbor does not change world blocks, and
                // invalidating the boundary strip here caused a synchronous
                // relight whenever the player crossed a 16-block boundary.
                if(m_world.chunkPinned(key.first,key.second)) {cleanupRemaining=true;continue;}
                retire(*chunk, false);
                m_cache.prefetched.erase(key);
                m_boundaryLightingChunks.erase(
                    packedChunkKey(key.first, key.second));
                activeChanged = true;
            }
            while (static_cast<int>(m_warmChunkOrder.size()) >
                   Config::CHUNK_WARM_CACHE_LIMIT) {
                const auto key = m_warmChunkOrder.front();
                m_warmChunkOrder.pop_front();
                m_warmChunkSet.erase(packedChunkKey(key.first, key.second));
                Chunk* chunk = store.findUnlocked(key.first, key.second);
                if (chunk == nullptr) continue;
                if(m_world.chunkPinned(key.first,key.second)) {m_warmChunkSet.insert(packedChunkKey(key.first,key.second));m_warmChunkOrder.push_back(key);cleanupRemaining=true;break;}
                m_world.retireChunkUnlocked(*chunk, false);
                m_cache.prefetched.erase(key);
                m_boundaryLightingChunks.erase(
                    packedChunkKey(key.first, key.second));
                activeChanged = true;
            }
            m_streamCleanupPending = cleanupRemaining;
        });
    }

    const int loadBudget = loadBudgetOverride > 0 ? loadBudgetOverride :
        (m_firstUpdate ? Config::INITIAL_CHUNK_LOADS_PER_FRAME
                       : Config::CHUNK_LOADS_PER_FRAME);
    m_firstUpdate = false;
    m_chunksPerFrame = Config::CHUNK_LOADS_PER_FRAME;
    int loaded = 0;
    while (m_streamCursor < m_desiredChunks.size() && loaded < loadBudget) {
        const auto key = m_desiredChunks[m_streamCursor++];
        if (m_visibleChunkSet.count(packedChunkKey(key.first, key.second)))
            ++m_visibleChunksVisited;
        if (!m_chunks.contains(key.first, key.second)) {
            m_chunks.get(key.first, key.second);
            ++loaded;
            activeChanged = true;
        } else if (m_warmChunkSet.erase(packedChunkKey(key.first, key.second)) != 0) {
            m_warmChunkOrder.erase(std::remove(
                m_warmChunkOrder.begin(), m_warmChunkOrder.end(), key),
                m_warmChunkOrder.end());
            if (Chunk* chunk = m_chunks.find(key.first, key.second)) {
                chunk->lifecycle = chunk->generated.load()
                    ? Chunk::LifecycleState::WaitingForMesh
                    : Chunk::LifecycleState::Requested;
                chunk->markDirty();
            }
            activeChanged = true;
        }
    }

    if (activeChanged) {
        // With explicit simulation interests, a pending retirement must
        // not promote the entire simulation and prefetch set to rendering.
        // Legacy callers retain visibility until the save handoff.
        m_chunks.rebuildActiveChunks(
            pcx, pcz, simulationDistance < 0 && m_streamCleanupPending &&
                m_localRenderEnabled && m_interest.guests.empty()
                ? nullptr : &m_visibleChunkSet,
            simulationDistance>=0 ? &m_simulationSet : m_streamCleanupPending ? nullptr :
                (m_interest.guests.empty() ? &m_visibleChunkSet : &m_desiredChunkSet));
        ++m_streamingRevision;
    }
}
