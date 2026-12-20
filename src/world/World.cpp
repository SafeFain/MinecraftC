#include "plugins/ContentQueries.h"
#include "plugins/GenerationValidation.h"
#include "world/World.h"
#include <climits>
#include "world/RedstoneBlocks.h"
#include "game/DimensionRules.h"
#include "world/NetherPortal.h"
#include "world/VoxelRaycast.h"
#include "world/BiomeLocator.h"
#if defined(MINECRAFTC_USE_NAMED_MODULES)
import minecraftc.core.runtime_clock;
#else
#include "core/RuntimeClock.h"
#endif
#include "world/ChunkMesh.h"
#include "threading/ThreadPool.h"
#include "threading/ParallelRead.h"
#include "debug/Log.h"
#include "Config.h"
#include "game/SaveStore.h"
#include "game/SurvivalRules.h"
#include "game/SurvivalBlockLogic.h"
#include "world/BlockEntityLogic.h"
#include "world/BlockLightLogic.h"
#include "world/FluidLogic.h"
#include "world/WorldGenContext.h"
#include "world/BiomeBlockLogic.h"

#include <cmath>
#include <algorithm>
#include <thread>
#include <chrono>
#include <unordered_set>
#include <limits>

namespace {
bool rayIntersectsBlockBounds(const glm::dvec3& origin,
                              const glm::dvec3& direction,
                              double maximumDistance,
                              const glm::ivec3& block,
                              const BlockCollisionBox& box,
                              double& hitDistance,
                              glm::ivec3& faceNormal) {
    double minimum = 0.0;
    double maximum = maximumDistance;
    glm::ivec3 enteringFace(0);
    const glm::dvec3 boundsMin = glm::dvec3(block) + glm::dvec3(box.min);
    const glm::dvec3 boundsMax = glm::dvec3(block) + glm::dvec3(box.max);
    for (int axis = 0; axis < 3; ++axis) {
        if (std::abs(direction[axis]) < 1e-12) {
            if (origin[axis] < boundsMin[axis] || origin[axis] > boundsMax[axis])
                return false;
            continue;
        }
        double nearDistance = (boundsMin[axis] - origin[axis]) / direction[axis];
        double farDistance = (boundsMax[axis] - origin[axis]) / direction[axis];
        int normalSign = -1;
        if (nearDistance > farDistance) {
            std::swap(nearDistance, farDistance);
            normalSign = 1;
        }
        if (nearDistance > minimum) {
            minimum = nearDistance;
            enteringFace = glm::ivec3(0);
            enteringFace[axis] = normalSign;
        }
        maximum = std::min(maximum, farDistance);
        if (minimum > maximum) return false;
    }
    if (maximum < 0.0 || minimum > maximumDistance) return false;
    hitDistance = minimum;
    faceNormal = enteringFace;
    return true;
}

}

void World::beginFluidBatch(uint64_t tick) {
    m_currentFluidTick = tick;
    m_fluidBatchActive = true;
    m_fluidMutations.clear();
    m_fluidMutations.reserve(512);
    m_uniqueFluidMutations.clear();
    m_fluidLightingPositions.clear();
    m_fluidMutationIndices.clear();
}

const std::vector<World::FluidMutation>& World::endFluidBatch() {
    if (!m_fluidBatchActive) return m_uniqueFluidMutations;
    m_fluidBatchActive = false;

    m_uniqueFluidMutations.reserve(m_fluidMutations.size());
    m_fluidMutationIndices.reserve(m_fluidMutations.size());
    for (const FluidMutation& mutation : m_fluidMutations) {
        const auto [it, inserted] = m_fluidMutationIndices.emplace(
            mutation.position, m_uniqueFluidMutations.size());
        if (inserted) {
            m_uniqueFluidMutations.push_back(mutation);
        } else {
            FluidMutation& existing = m_uniqueFluidMutations[it->second];
            existing.current = mutation.current;
        }
    }
    m_fluidMutations.clear();

    m_fluidLightingPositions.reserve(m_uniqueFluidMutations.size());
    for (const FluidMutation& mutation : m_uniqueFluidMutations) {
        if (mutation.previous == mutation.current) continue;
        if (getLightEmission(mutation.previous) !=
                getLightEmission(mutation.current) ||
            getLightDampening(mutation.previous) !=
                getLightDampening(mutation.current))
            m_fluidLightingPositions.push_back(mutation.position);
    }
    if (!m_fluidLightingPositions.empty())
        m_lighting.updateLightingBatch(m_fluidLightingPositions);
    return m_uniqueFluidMutations;
}

World::World()
    : m_generator(Config::WORLD_SEED, WorldType::Normal,
                  DimensionId::Overworld) {
    m_lod.reset(&m_generator);
    m_persistence.snapshotTimers=[this](int x,int z,auto& out,auto& ticks){snapshotTimers(x,z,out,ticks);};
    m_persistence.setContainerChangeCallback([this](glm::ivec3 p){notifyContainerChanged(p);});
}

void World::resetForNewSeed(
    uint64_t newSeed, WorldType worldType, DimensionId dimension,Plugins::GenerationConfig config) {
    if(dimension!=DimensionId::Overworld&&config==Plugins::GenerationConfig{})
        config=Plugins::dimensionContent(dimension).generation;
    Plugins::validateGeneration(config,static_cast<uint32_t>(dimension));
    if (m_threadPool) m_threadPool->waitIdle();
    m_meshes.releaseAllMeshes();
    m_lod.reset(nullptr);
    // Flush the streaming cache lane while chunk snapshots are still owned by
    // the store; the next world must not inherit a half-written cache chain.
    m_streamer.clear();
    m_chunks.withUnique([&](ChunkStore& store) {
        store.clearUnlocked();
    });
    m_fluids.clear();
    m_scheduler=BlockUpdateScheduler{};
    m_redstone=RedstoneWorldState{};
    m_ordinary={};m_naturalStats={};m_leafPaths.clear();
    m_dependencies={};
    m_limitSimulation=false;m_changedTimerChunks.clear();
    m_pausedUpdates.clear();m_neighbors.clear();m_notified.clear();
    m_pendingBlockChanges.clear();m_blockTransaction=m_pistonCommit=m_runningInteractive=false;
    m_fluidBatchActive = false;
    m_fluidMutations.clear();
    m_uniqueFluidMutations.clear();
    m_fluidLightingPositions.clear();
    m_fluidMutationIndices.clear();
    m_currentFluidTick = 0;
    m_replicaMode = false;
    m_streamer.setExternalSnapshots(false);
    m_streamer.setRenderDistanceLimit(std::numeric_limits<int>::max());
    m_persistence.clear();
    m_supportDrops.clear(); m_fallingBlocks.clear();
    m_pendingDoorPower.clear();
    m_interactionSounds.clear();
    m_simulation.clear();
    m_lighting.reset();
    m_lighting.setSkyLight(dimensionRules(dimension).skyLight);
    // Placement-new: WorldGenerator contains reference members (Noise&),
    // so move assignment is deleted. Reconstruct in-place.
    m_generator.~WorldGenerator();
    new (&m_generator) WorldGenerator(newSeed, worldType, dimension,std::move(config));
    m_lod.reset(&m_generator);
    if(m_saveStore && !m_replicaMode) {
        m_redstone.motions=m_saveStore->loadPistonMotions();
        for(const auto& motion:m_redstone.motions) {
            m_redstone.nextMotion=std::max(m_redstone.nextMotion,motion.id);
            for(const auto& edit:motion.edits())if(!m_redstone.reservations.emplace(edit.first,motion.id).second)throw std::runtime_error("Overlapping piston journal entries");
        }
    }
}

World::~World() {
    if (m_threadPool) m_threadPool->waitIdle();
    m_meshes.releaseAllMeshes();
    m_lod.releaseGpuMeshes();
}

void World::invalidateLeafColumn(int cx,int cz) {
    // A witnessed path may cross this chunk even if its leaf is next door.
    for(int sx=cx-1;sx<=cx+1;++sx)for(int sz=cz-1;sz<=cz+1;++sz) {
        auto first=m_leafPaths.lower_bound({sx,sz,INT_MIN});
        auto last=m_leafPaths.upper_bound({sx,sz,INT_MAX});
        m_leafPaths.erase(first,last);
    }
}

void World::retireChunkUnlocked(Chunk& chunk, bool keepWarm) {
    m_redstone.fullGraph=true;m_redstone.dirty=true;m_redstone.propagation.reset();m_redstone.graph.reset();
    const int cx = chunk.cx;
    const int cz = chunk.cz;
    invalidateLeafColumn(cx,cz);
    retireRedstoneChunkUnlocked(cx,cz,keepWarm);
    auto& queue=m_scheduler;
    auto& paused=m_pausedUpdates[{cx,cz}];
    for(const auto& e:queue.pauseChunk(cx,cz,m_currentFluidTick)) {
        paused.push_back(e);
        if(m_dependencies.targets.contains({e.position,e.kind})) {
            m_dependencies.forget({e.position,e.kind});
            paused.back().due=1;
        }
        if(e.kind==Redstone::EventKind::Button) {
            // The streamer owns the unique store lock through retirement.
            if(auto* state=const_cast<BlockEntity*>(m_persistence.getBlockEntityUnlocked(Redstone::vector(e.position))))
                state->buttonRemaining=static_cast<uint16_t>(e.due);
        }
    }
    if(!paused.empty())m_persistence.markTimers(cx,cz);
    else m_pausedUpdates.erase({cx,cz});

    // The streamer holds the chunk-store lock. Persist the live chunk before
    // releasing its GPU mesh or erasing any in-memory save bookkeeping.
    m_persistence.saveOverrides(cx, cz);
    m_persistence.saveBlockEntities(cx, cz);
    m_meshes.releaseChunkMesh(&chunk);
    if (keepWarm) {
        chunk.markDirty();
        chunk.lifecycle = Chunk::LifecycleState::Warm;
        return;
    }
    m_pausedUpdates.erase({cx,cz});
    m_chunks.eraseUnlocked(cx, cz);
    m_persistence.eraseOverridesApplied(cx, cz);
    m_persistence.eraseBlockEntities(cx, cz);
    m_persistence.eraseBlockEntitiesApplied(cx, cz);
}

void World::installLoadedChunkDataUnlocked(
    int cx, int cz, const std::vector<BlockOverride>& overrides,
    const std::vector<PersistedBlockEntity>& entities,const std::vector<SavedBlockTick>& ticks) {
    m_persistence.installLoadedChunkDataUnlocked(cx, cz, overrides, entities);
    m_persistence.pendingTicks[{cx,cz}]=ticks;
}

void World::forEachOverrideInChunkUnlocked(
    int cx, int cz,
    const std::function<void(uint32_t, BlockId)>& visitor) const {
    m_persistence.forEachOverrideInChunkUnlocked(cx, cz, visitor);
}

bool World::overridesAppliedUnlocked(int cx, int cz) const {
    return m_persistence.isOverridesApplied(cx, cz);
}

void World::applySavedChunkDataUnlocked(int cx, int cz) {
    m_redstone.fullGraph=true;m_redstone.dirty=true;m_redstone.propagation.reset();m_redstone.graph.reset();
    m_persistence.applySavedOverridesUnlocked(cx, cz);
    m_persistence.loadBlockEntities(cx, cz);
    auto pending=m_persistence.pendingTicks.extract({cx,cz});
    if(pending)touchTimerChunk({cx,cz});
    if(pending)for(const auto& t:pending.mapped()) {
        const glm::ivec3 p{cx*16+int(t.index%16),Config::WORLD_MIN_Y+int(t.index/256),cz*16+int(t.index/16%16)};
        using K=Redstone::EventKind;
        const auto kind=t.support?K::Support:isGravityBlock(t.block)?K::Gravity:isLeafBlock(t.block)?
            K::Leaf:t.block==BlockId::WATER?K::Water:K::Lava;
        const auto now=kind>=K::Water?m_currentFluidTick:m_scheduler.tick();
        m_scheduler.scheduleAt(Redstone::position(p),kind,now+t.remaining,static_cast<uint16_t>(t.block),
                               false,t.sequence,t.generation);
    }
    m_persistence.forEachOverrideInChunkUnlocked(cx,cz,[&](uint32_t index,BlockId id){
        const glm::ivec3 position{cx*16+int(index%16),Config::WORLD_MIN_Y+int(index/256),cz*16+int((index/16)%16)};
        const auto entity=m_persistence.getBlockEntityUnlocked(position);
        ButtonState button;
        if (isGravityBlock(id) || attachmentFace(id))
            if(!m_scheduler.hasScheduledTick({Redstone::position(position),0,Redstone::EventKind::Support}))
                scheduleOrdinary(position,Redstone::EventKind::Support,id,1);
        if(entity && (entity->type==BlockEntityType::Resource ||
                      (entity->type==BlockEntityType::Button && decodeButton(id,button) && button.pressed))) {
            const bool resource=entity->type==BlockEntityType::Resource;
            touchTimerChunk({cx,cz});
            m_scheduler.scheduleAt(Redstone::position(position),
                resource?Redstone::EventKind::Restore:Redstone::EventKind::Button,
                m_scheduler.tick()+(resource?entity->resourceRemaining:entity->buttonRemaining),
                resource?entity->resourceBlock:static_cast<uint16_t>(id),false,
                entity->timerSequence,entity->timerGeneration);
        }
        registerRedstone(position,id,false,entity?&entity->circuitState:nullptr);
    });
}

void World::registerGeneratedBlockEntityUnlocked(
    int cx, int cz, uint32_t localIndex, BlockId id,
    StructureLootProfile lootProfile, uint64_t lootSeed,
    const RegionGenerationData::PendingBlock* metadata) {
    m_persistence.registerGeneratedBlockEntityUnlocked(
        cx, cz, localIndex, id, lootProfile, lootSeed, metadata);
}

void World::scheduleLoadedTorchesUnlocked(const Chunk& chunk) {
    // v23 structures and old saves only encode a standing torch. Inspect the
    // published blocks after overrides without changing the seeded base cache.
    const auto* begin = chunk.rawBlocks();
    const auto* end = begin + Config::CHUNK_VOLUME;
    for (auto* it = begin; (it = std::find(it, end, uint16_t(BlockId::TORCH))) != end; ++it) {
        const int i = static_cast<int>(it - begin);
        constexpr int layer = Config::CHUNK_SIZE_X * Config::CHUNK_SIZE_Z;
        if (i >= layer && supportsAttachment(BlockId(it[-layer]),BlockId::TORCH,FaceDir::TOP)) continue;
        int x,z,y;
        decodeChunkIndex(static_cast<uint32_t>(i),x,z,y);
        const glm::ivec3 p{chunk.worldX()+x,y,chunk.worldZ()+z};
        scheduleOrdinary(p, Redstone::EventKind::Support, BlockId::TORCH, 1);
    }
}

void World::markStreamingLightDirty() {
    m_lighting.markDirty();
}

void World::scheduleStreamingFluid(const glm::ivec3& position) {
    m_fluids.scheduleAround(position);
}

void World::rebuildStreamingLightingIfDirty() {
    if (m_lighting.dirty()) m_lighting.rebuild();
}

// ── Block queries ─────────────────────────────────────────────────────

std::optional<BlockId> World::getLoadedBlock(int worldX, int worldY, int worldZ) const {
    if (!Config::isValidWorldY(worldY)) return std::nullopt;
    const int cx = worldToChunkX(static_cast<double>(worldX));
    const int cz = worldToChunkZ(static_cast<double>(worldZ));
    const Chunk* chunk = m_chunks.find(cx,cz);
    if (!chunk || !chunk->generated.load() ||
        chunk->lifecycle.load() == Chunk::LifecycleState::Warm) return std::nullopt;
    if(m_limitSimulation && m_runningInteractive && !m_redstone.activeChunks.contains({cx,cz}))return std::nullopt;
    if(m_redstone.evaluating && redstoneTickPending() && !m_redstone.activeChunks.count({cx,cz}))return std::nullopt;
    if(!m_redstone.evaluating && !m_runningInteractive && !m_pistonCommit) {
        const auto before=m_redstone.committedBefore.find({worldX,worldY,worldZ});
        if(before!=m_redstone.committedBefore.end())return before->second;
    }
    return chunk->getBlock(worldX-cx*Config::CHUNK_SIZE_X,worldY,
                           worldZ-cz*Config::CHUNK_SIZE_Z);
}

BlockId World::getBlock(int worldX, int worldY, int worldZ) const {
    if(!m_redstone.evaluating && !m_runningInteractive && !m_pistonCommit) {
        const auto before=m_redstone.committedBefore.find({worldX,worldY,worldZ});
        if(before!=m_redstone.committedBefore.end())return before->second;
    }
    if (!Config::isValidWorldY(worldY)) {
        return BlockId::AIR;
    }

    int cx = worldToChunkX(static_cast<double>(worldX));
    int cz = worldToChunkZ(static_cast<double>(worldZ));

    int lx = worldX - cx * Config::CHUNK_SIZE_X;
    int lz = worldZ - cz * Config::CHUNK_SIZE_Z;
    if (lx < 0) { cx -= 1; lx += Config::CHUNK_SIZE_X; }
    if (lz < 0) { cz -= 1; lz += Config::CHUNK_SIZE_Z; }

    const Chunk* chunk = m_chunks.find(cx, cz);
    if (chunk != nullptr) {
        return chunk->getBlock(lx, worldY, lz);
    }

    return BlockId::AIR;
}
uint8_t World::getBlockLight(int worldX, int worldY, int worldZ) const {
    return getLight(worldX, worldY, worldZ).block;
}

uint8_t World::getSkyLight(int worldX, int worldY, int worldZ) const {
    return getLight(worldX, worldY, worldZ).sky;
}

LightSample World::getLight(int worldX, int worldY, int worldZ) const {
    if (!Config::isValidWorldY(worldY)) return {};
    const int cx = worldToChunkX(worldX), cz = worldToChunkZ(worldZ);
    const int lx = worldX - cx * Config::CHUNK_SIZE_X;
    const int lz = worldZ - cz * Config::CHUNK_SIZE_Z;
    const Chunk* chunk = m_chunks.find(cx, cz);
    return chunk == nullptr ? LightSample{} :
        unpackLight(chunk->getPackedLight(lx, worldY, lz));
}

SmoothLightSample World::sampleLight(const glm::dvec3& position) const {
    const int x0=static_cast<int>(std::floor(position.x));
    const int y0=static_cast<int>(std::floor(position.y));
    const int z0=static_cast<int>(std::floor(position.z));
    const glm::dvec3 fraction=position-glm::dvec3(x0,y0,z0);
    double sky=0.0,block=0.0;
    for(int dz=0;dz<=1;++dz)for(int dy=0;dy<=1;++dy)for(int dx=0;dx<=1;++dx){
        const double weight=(dx?fraction.x:1.0-fraction.x)*
            (dy?fraction.y:1.0-fraction.y)*(dz?fraction.z:1.0-fraction.z);
        const LightSample light=getLight(x0+dx,y0+dy,z0+dz);
        sky+=weight*light.sky;block+=weight*light.block;
    }
    return {static_cast<float>(sky/15.0),static_cast<float>(block/15.0)};
}

int World::getSurfaceY(int worldX, int worldZ) const {
    const int cx = worldToChunkX(worldX), cz = worldToChunkZ(worldZ);
    const int lx = worldX - cx * Config::CHUNK_SIZE_X;
    const int lz = worldZ - cz * Config::CHUNK_SIZE_Z;
    const Chunk* chunk = m_chunks.find(cx, cz);
    if (chunk == nullptr || !chunk->generated.load())
        return Config::WORLD_MAX_Y;
    return chunk->getColumnMaxY(lx, lz);
}

bool World::hasSkyAccess(int worldX, int worldY, int worldZ) const {
    return worldY >= getSurfaceY(worldX, worldZ);
}

PrecipitationType World::precipitationAt(
    int worldX, int worldY, int worldZ) const {
    if(!dimensionRules(dimension()).weather)return PrecipitationType::None;
    const HeightBiome sample = m_generator.queryHeightBiome(worldX, worldZ);
    return precipitationFor(sample.biome, worldY);
}

Biome World::biomeAt(int worldX, int worldZ) const {
    return m_generator.queryHeightBiome(worldX, worldZ).biome;
}

CaveBiome World::caveBiomeAt(int worldX, int worldY, int worldZ) const {
    return m_generator.caveBiomeAt(worldX, worldY, worldZ);
}

std::optional<glm::ivec2> World::locateBiome(
    Biome biome, int worldX, int worldZ) const {
    return locateNearestBiome(glm::ivec2(worldX, worldZ), biome,
        [this](int x, int z) { return biomeAt(x, z); });
}

std::optional<glm::ivec3> World::locateStructure(
    StructureType type, int worldX, int worldZ) const {
    if (m_generator.worldType() != WorldType::Normal) return {};
    const auto alias=Plugins::content().extensions.legacyStructureAliases.find(static_cast<uint32_t>(type));
    if(alias!=Plugins::content().extensions.legacyStructureAliases.end()) {
        const auto found=m_generator.locatePluginStructure(alias->second,worldX,worldZ);
        if(found)return glm::ivec3(found->anchor[0],found->anchor[1],found->anchor[2]);
        return {};
    }
    if(m_generator.customGenerator())return {};
    const auto location=m_generator.getStructureGenerator().locateNearest(type,worldX,worldZ);
    if (!location) return {};
    return glm::ivec3(location->worldX, location->baseY, location->worldZ);
}

glm::dvec3 World::findSafeSpawn(int maximumRadius) const {
    if(const auto sampled=m_generator.sampleDimensionSpawn())return *sampled;

    glm::ivec2 best{0};
    glm::ivec2 fallback{0};
    bool hasFallback = false;
    int bestScore = std::numeric_limits<int>::max();
    constexpr int step = 8;
    for (int radius = 0; radius <= maximumRadius; radius += step) {
        for (int z = -radius; z <= radius; z += step) {
            for (int x = -radius; x <= radius; x += step) {
                if (radius > 0 && std::abs(x) != radius && std::abs(z) != radius)
                    continue;
                const SurfaceColumn center = m_generator.sampleTerrainColumn(x, z);
                if (center.height <= center.waterLevel || center.river ||
                    center.biome == Biome::OCEAN || center.biome == Biome::DEEP_OCEAN ||
                    center.biome == Biome::BLACK_SAND_COAST ||
                    center.height >= Config::WORLD_MAX_Y - 8)
                    continue;

                if (!hasFallback) {
                    fallback = {x, z};
                    hasFallback = true;
                }
                int relief = 0;
                for (const glm::ivec2 offset : {glm::ivec2{-2, 0}, {2, 0},
                                                {0, -2}, {0, 2}}) {
                    const SurfaceColumn neighbor = m_generator.sampleTerrainColumn(
                        x + offset.x, z + offset.y);
                    relief = std::max(relief, std::abs(neighbor.height - center.height));
                }
                const int score = relief * 100 + radius;
                if (relief <= 2 && score < bestScore) {
                    best = {x, z};
                    bestScore = score;
                }
            }
        }
        if (bestScore != std::numeric_limits<int>::max()) break;
    }
    if (bestScore == std::numeric_limits<int>::max() && hasFallback)
        best = fallback;
    const SurfaceColumn chosen = m_generator.sampleTerrainColumn(best.x, best.y);
    return {static_cast<double>(best.x) + 0.5,
            static_cast<double>(chosen.height) + 1.01,
            static_cast<double>(best.y) + 0.5};
}

bool World::placePlayerBlock(glm::ivec3 p,BlockId id) {
    if (const auto face = attachmentFace(id)) {
        const auto q = p - faceOffset(*face);
        const auto support = getLoadedBlock(q.x,q.y,q.z);
        if (!support || !supportsAttachment(*support,id,*face)) return false;
        const auto old = getLoadedBlock(p.x,p.y,p.z);
        if (!old) return false;
        const auto* behavior = Plugins::blockBehavior(*old);
        if (*old != BlockId::AIR && *old != BlockId::SNOW_LAYER &&
            !(behavior && behavior->replaceable)) return false;
    }
    if(id==BlockId::SUNFLOWER_BOTTOM) {
        auto batch=beginBlockEditBatch();
        batch.setBlock(p,id);
        batch.setBlock(p+glm::ivec3(0,1,0),BlockId::SUNFLOWER_TOP);
        return batch.commit() && getLoadedBlock(p.x,p.y,p.z)==id;
    }
    auto batch=beginBlockEditBatch(BlockEditMode::Normal);
    batch.setBlock(p,id);
    if(!batch.commit() || getLoadedBlock(p.x,p.y,p.z)!=id)return false;
    if(isLeafBlock(id))m_persistence.protectLeaf(p);
    return true;
}

namespace {
// Share expanded canopy nodes within an ordinary phase. The cache is
// discarded between phases and invalidated by any non-decay mutation.
struct LeafDistanceSystem {
    // An in-section path is sufficient evidence of support. Absence is
    // inconclusive, as a shorter path may cross a section or chunk boundary.
    struct Region {
        Chunk::SectionBlocks blocks;
        std::array<uint8_t,4096> distance{};
        uint64_t revision=0;
        size_t expanded=0;
        void solve(size_t limit) {
            std::vector<int> frontier;
            for(int i=0;i<4096;++i) {
                if(BlockBehaviorRegistry::trunk(static_cast<BlockId>(blocks[i])))frontier.push_back(i);
            }
            for(size_t head=0;head<frontier.size() && expanded<limit;++head) {
                const int at=frontier[head];
                if(distance[at]>=6)break;
                ++expanded;
                const auto visit=[&](int next) {
                    if(!distance[next] && isLeafBlock(static_cast<BlockId>(blocks[next]))) {
                        distance[next]=uint8_t(distance[at]+1);
                        frontier.push_back(next);
                    }
                };
                if(at%16>0)visit(at-1);
                if(at%16<15)visit(at+1);
                if(at/16%16>0)visit(at-16);
                if(at/16%16<15)visit(at+16);
                if(at>=256)visit(at-256);
                if(at<3840)visit(at+256);
            }
        }
    };

    struct Node {
        std::vector<Redstone::Position> leaves;
        std::optional<std::pair<int,int>> missing;
        int distance=7;
    };
    std::map<Redstone::Position,Node> nodes;

    // Distances are witnessed paths. Relax the expanded graph when a trunk
    // or a shorter route is discovered. Unexpanded cells remain unknown.
    void propagate(Redstone::Position root) {
        auto& start=nodes.at(root);
        for (auto neighbor:start.leaves) {
            const auto found=nodes.find(neighbor);
            if (found!=nodes.end()) start.distance=std::min(start.distance,found->second.distance+1);
        }
        if (start.distance>=6) return;
        std::vector<Redstone::Position> work{root};
        for (size_t cursor=0;cursor<work.size();++cursor) {
            const auto& node=nodes.at(work[cursor]);
            for (auto neighbor:node.leaves) {
                const auto found=nodes.find(neighbor);
                if (found==nodes.end() || found->second.distance<=node.distance+1) continue;
                found->second.distance=node.distance+1;
                if (found->second.distance<6) work.push_back(neighbor);
            }
        }
    }

    std::optional<std::pair<int,int>> dependency;
    std::optional<int> distance(World& world,glm::ivec3 p,size_t& budget) {
        dependency.reset();
        const auto start=Redstone::position(p);
        const auto cached=nodes.find(start);
        if (cached!=nodes.end() && cached->second.distance<=6) return cached->second.distance;
        std::map<Redstone::Position,int> reached{{start,0}};
        std::vector<Redstone::Position> frontier{start};
        for(size_t i=0;i<frontier.size();++i) {
            const auto q=frontier[i];
            const auto depth=reached.at(q);
            auto it=nodes.find(q);
            if(it==nodes.end()) {
                if(!budget)return std::nullopt;
                --budget;
                Node node;
                for(int side=0;side<6;++side) {
                    const auto n=Redstone::vector(q)+faceOffset(static_cast<FaceDir>(side));
                    if (!dimensionRules(world.dimension()).contains(n.y))continue;
                    const auto b=world.getLoadedBlock(n.x,n.y,n.z);
                    if(!b)node.missing=std::pair{World::worldToChunkX(n.x),World::worldToChunkZ(n.z)};
                    else if(BlockBehaviorRegistry::trunk(*b))node.distance=1;
                    else if(isLeafBlock(*b))node.leaves.push_back(Redstone::position(n));
                }
                it=nodes.emplace(q,std::move(node)).first;
                propagate(q);
            }
            const auto& node=it->second;
            if(node.missing)dependency=node.missing;
            if(depth+node.distance<=6)return depth+node.distance;
            if(depth==5)continue;
            for(auto n:node.leaves)
                if(reached.emplace(n,depth+1).second)frontier.push_back(n);
        }
        if(dependency)return std::nullopt;
        return 7;
    }
};
} // namespace

void World::setBlock(int worldX, int worldY, int worldZ, BlockId id) {
    if(redstoneTickPending() && !m_runningInteractive && !m_pistonCommit) {
        m_redstone.externalEdits[{worldX,worldY,worldZ}]=id;return;
    }
    setBlockInternal(worldX,worldY,worldZ,id,true);
}

bool World::placeBed(const glm::ivec3& foot, BedDirection direction) {
    const glm::ivec3 head = foot + bedDirectionOffset(direction);
    if (!dimensionRules(dimension()).contains(foot.y) || !dimensionRules(dimension()).contains(head.y) ||
        !generatedAt(foot.x, foot.z) || !generatedAt(head.x, head.z) ||
        getBlock(foot.x, foot.y, foot.z) != BlockId::AIR ||
        getBlock(head.x, head.y, head.z) != BlockId::AIR ||
        !isFullCollisionBlock(getBlock(foot.x, foot.y - 1, foot.z)) ||
        !isFullCollisionBlock(getBlock(head.x, head.y - 1, head.z))) {
        return false;
    }
    auto batch=beginBlockEditBatch();
    batch.setBlock(foot,bedBlock(BedPart::Foot,direction));
    batch.setBlock(head,bedBlock(BedPart::Head,direction));
    return batch.commit();
}

std::optional<glm::ivec3> World::validBedFoot(
    const glm::ivec3& position) const {
    const BlockId selected = getBlock(position.x, position.y, position.z);
    BedPart part = BedPart::Foot;
    BedDirection direction = BedDirection::North;
    if (!decodeBed(selected, part, direction)) return std::nullopt;
    const glm::ivec3 foot = part == BedPart::Foot
        ? position : position - bedDirectionOffset(direction);
    const glm::ivec3 head = foot + bedDirectionOffset(direction);
    if (getBlock(foot.x, foot.y, foot.z) != bedBlock(BedPart::Foot, direction) ||
        getBlock(head.x, head.y, head.z) != bedBlock(BedPart::Head, direction)) {
        return std::nullopt;
    }
    return foot;
}

void World::setDerivedBlock(const glm::ivec3& position, BlockId id) {
    if (!generatedAt(position.x,position.z)) return;
    // v27 keeps transient levels as well as source cells. Receding flow must
    // persist AIR too, including when it replaced a previously saved plant.
    setBlockInternal(position.x,position.y,position.z,id,true);
}

void World::setBlockInternal(int worldX, int worldY, int worldZ, BlockId id,
                             bool recordOverride) {
    if(!m_pistonCommit && pistonReserved({worldX,worldY,worldZ}))return;
    if (m_replicaMode || !Config::isValidWorldY(worldY) || !dimensionRules(dimension()).contains(worldY)) return;
    if(dimensionRules(dimension()).ultrawarm && isWater(id))id=BlockId::AIR;
    const BlockId previous = getBlock(worldX, worldY, worldZ);
    if (previous == id) return;
    if(redstoneTickPending())m_redstone.committedBefore.emplace(Redstone::Position{worldX,worldY,worldZ},previous);
    // Replacing fluid with air is still a fluid-surface change. Replacing it
    // with an ordinary block is a player edit and must bypass the fluid mesh
    // merge window immediately.

    int cx = worldToChunkX(static_cast<double>(worldX));
    int cz = worldToChunkZ(static_cast<double>(worldZ));

    int lx = worldX - cx * Config::CHUNK_SIZE_X;
    int lz = worldZ - cz * Config::CHUNK_SIZE_Z;
    if (lx < 0) { cx -= 1; lx += Config::CHUNK_SIZE_X; }
    if (lz < 0) { cz -= 1; lz += Config::CHUNK_SIZE_Z; }

    Chunk* chunk = getChunk(cx, cz);
    chunk->setBlock(lx, worldY, lz, id);
    const uint32_t localIndex = static_cast<uint32_t>(
        lx + lz * Config::CHUNK_SIZE_X +
        Config::worldYToStorageY(worldY) *
            Config::CHUNK_SIZE_X * Config::CHUNK_SIZE_Z);
    if (recordOverride) {
        m_persistence.recordOverride(cx, cz, localIndex, id);
    }
    const glm::ivec3 position{worldX,worldY,worldZ};
    if(m_blockTransaction) {m_pendingBlockChanges.push_back({position,previous,id,recordOverride,chunk->blockRevision()});return;}
    finishBlockChange(position,previous,id,recordOverride);
}

World::LeafSection World::leafSection(Redstone::Position p) {
    return {worldToChunkX(p.x),worldToChunkZ(p.z),(p.y-Config::WORLD_MIN_Y)/16};
}

void World::invalidateCanopy(glm::ivec3 p) {
    // Invalidate whole intersecting sections. Once erased, overlapping
    // edits have no additional nodes to touch.
    if(m_leafPaths.empty())return;
    for(int x=worldToChunkX(p.x-6);x<=worldToChunkX(p.x+6);++x)
        for(int z=worldToChunkZ(p.z-6);z<=worldToChunkZ(p.z+6);++z)
            for(int y=(p.y-6-Config::WORLD_MIN_Y)/16;y<=(p.y+6-Config::WORLD_MIN_Y)/16;++y)
                m_leafPaths.erase({x,z,y});
}

void World::finishBlockChange(const glm::ivec3& position,BlockId previous,BlockId id,bool recordOverride,uint64_t revision) {
    if(isLeafBlock(previous) || isLeafBlock(id) || BlockBehaviorRegistry::trunk(previous) ||
       BlockBehaviorRegistry::trunk(id))invalidateCanopy(position);
    const int worldX=position.x,worldY=position.y,worldZ=position.z;
    const int cx=worldToChunkX(worldX),cz=worldToChunkZ(worldZ);
    const int lx=worldX-cx*16,lz=worldZ-cz*16;
    const auto localIndex=static_cast<uint32_t>(lx+lz*16+Config::worldYToStorageY(worldY)*256);
    auto* chunk=m_chunks.find(cx,cz);
    if(m_pistonCommit && !m_redstone.publishing)m_redstone.atomicMeshes.emplace(cx,cz);
    const bool fluidMutation=isFluid(id)||(isFluid(previous)&&id==BlockId::AIR);
    if(m_blockMutationCallback)m_blockMutationCallback(cx,cz,revision?revision:chunk->blockRevision(),localIndex,id,recordOverride);
    BlockBehaviorRegistry::onRemoved(*this,position,previous);
    BlockBehaviorRegistry::onPlaced(*this,position,id);
    if (m_fluidBatchActive) {
        if (fluidMutation) chunk->markFluidMutation(m_currentFluidTick);
        else chunk->markNonFluidMutation();
        m_fluidMutations.push_back({position, previous, id});
    } else {
        if (fluidMutation) chunk->markFluidMutation(m_currentFluidTick);
        else chunk->markNonFluidMutation();
        // A transaction has already relit its entire write set. Individual
        // writes and the resumable circuit effect pass still own this work.
        if(!revision || m_redstone.publishing)m_lighting.updateLightingAt(position);
    }

    auto markNeighbor = [&](int neighborX, int neighborZ) {
        Chunk* neighbor = m_chunks.find(neighborX, neighborZ);
        if (neighbor == nullptr) return;
        neighbor->markDirty();
        if(m_pistonCommit && !m_redstone.publishing)m_redstone.atomicMeshes.emplace(neighborX,neighborZ);
        if (fluidMutation)
            neighbor->markFluidMutation(m_currentFluidTick);
        else
            neighbor->markNonFluidMutation();
    };
    if (lx == 0) markNeighbor(cx - 1, cz);
    if (lx == Config::CHUNK_SIZE_X - 1) markNeighbor(cx + 1, cz);
    if (lz == 0) markNeighbor(cx, cz - 1);
    if (lz == Config::CHUNK_SIZE_Z - 1) markNeighbor(cx, cz + 1);
    if (!m_fluidBatchActive) {
        m_fluids.onBlockChanged(position, previous, id);
        m_fluids.scheduleAround(position);
    }
    if(!m_portalValidationActive && NetherPortal::isPortal(id)) {
        const auto frame=NetherPortal::find([&](glm::ivec3 q){return getBlock(q.x,q.y,q.z);},position,id==BlockId::NETHER_PORTAL_Z,true);
        if(frame)indexNetherPortal(frame->origin);
    }
    if(!m_portalValidationActive && (previous==BlockId::OBSIDIAN || NetherPortal::isPortal(previous))) {
        struct Guard { bool& flag; ~Guard(){flag=false;} } guard{m_portalValidationActive};
        m_portalValidationActive=true;
        NetherPortal::invalidateAround(*this,position);
    }
    if(const auto state=Redstone::blockState(previous);(isTorch(previous) || (state && Redstone::thin(state->kind))) && isFluid(id)) {
        if(!recordOverride)m_persistence.recordOverride(cx,cz,localIndex,BlockId::AIR);
        if(gameRules().boolean(GameRuleId::BlockDrops))m_supportDrops.push_back({position,{itemForBlock(previous),1,0}});
    }
    redstoneChanged(position,previous,id);
    if(!m_pairMutation && Redstone::native(previous)) {
        const auto state=Redstone::blockState(previous);
        if(state && state->kind==Redstone::Kind::Piston && state->power) {
            const auto head=position+Redstone::vector(Redstone::offset(state->facing));
            const auto headId=getLoadedBlock(head.x,head.y,head.z);
            if(headId && Redstone::native(*headId) && Redstone::pistonHead(Redstone::nativeSlot(*headId)))setBlock(head.x,head.y,head.z,BlockId::AIR);
        } else if(Redstone::pistonHead(Redstone::nativeSlot(previous))) {
            const auto face=static_cast<Redstone::Face>((unsigned(Redstone::nativeSlot(previous))-unsigned(Redstone::NativeBlock::PISTON_HEAD_FIRST))%6);
            const auto base=position-Redstone::vector(Redstone::offset(face));
            const auto baseId=getLoadedBlock(base.x,base.y,base.z);const auto piston=baseId?Redstone::blockState(*baseId):std::nullopt;
            if(piston && piston->kind==Redstone::Kind::Piston && piston->facing==face && piston->power) {
                if(gameRules().boolean(GameRuleId::BlockDrops))m_supportDrops.push_back({base,{itemForBlock(*baseId),1,0}});
                setBlock(base.x,base.y,base.z,BlockId::AIR);
            }
        }
    }
    DoorState oldDoor, newDoor;
    if (!m_pairMutation && decodeDoor(previous,oldDoor) &&
        (!decodeDoor(id,newDoor) || !sameDoorFamily(newDoor,oldDoor) || newDoor.upper!=oldDoor.upper)) {
        const glm::ivec3 partner=position+glm::ivec3(0,oldDoor.upper?-1:1,0);
        DoorState other;
        if(decodeDoor(getBlock(partner.x,partner.y,partner.z),other) &&
           sameDoorFamily(other,oldDoor) && other.upper!=oldDoor.upper)
            setBlockInternal(partner.x,partner.y,partner.z,BlockId::AIR,recordOverride);
    }
    ButtonState oldButton;
    if(decodeButton(previous,oldButton)) updateButtonPower(position,oldButton);
    if (!m_pairMutation) validateInteractiveNeighbors(position,previous,id);
    if (isBed(previous)) {
        BedPart previousPart = BedPart::Foot;
        BedDirection previousDirection = BedDirection::North;
        decodeBed(previous, previousPart, previousDirection);
        const glm::ivec3 partner = glm::ivec3(worldX, worldY, worldZ) +
                                   bedPartnerOffset(previous);
        const BlockId expected = bedBlock(
            previousPart == BedPart::Foot ? BedPart::Head : BedPart::Foot,
            previousDirection);
        if (getBlock(partner.x, partner.y, partner.z) == expected) {
            setBlockInternal(partner.x, partner.y, partner.z,
                             BlockId::AIR, recordOverride);
        }
    }
    if (id == BlockId::AIR && previous == BlockId::SUNFLOWER_BOTTOM &&
        worldY + 1 < Config::WORLD_MAX_Y &&
        getBlock(worldX, worldY + 1, worldZ) == BlockId::SUNFLOWER_TOP)
        setBlockInternal(worldX,worldY+1,worldZ,BlockId::AIR,recordOverride);
    if (id == BlockId::AIR && previous == BlockId::SUNFLOWER_TOP &&
        worldY > Config::WORLD_MIN_Y &&
        getBlock(worldX, worldY - 1, worldZ) == BlockId::SUNFLOWER_BOTTOM)
        setBlockInternal(worldX,worldY-1,worldZ,BlockId::AIR,recordOverride);
}

bool World::generatedAt(int worldX, int worldZ) const {
    const int cx = worldToChunkX(worldX);
    const int cz = worldToChunkZ(worldZ);
    if(m_limitSimulation && m_fluidBatchActive && !m_redstone.activeChunks.contains({cx,cz}))return false;
    return m_chunks.isGenerated(cx, cz);
}

// ── Chunk access ──────────────────────────────────────────────────────

Chunk* World::getChunk(int cx, int cz) {
    return m_chunks.get(cx, cz);
}

std::optional<World::RaycastHit> World::raycast(const glm::dvec3& origin,
                                                 const glm::vec3& direction,
                                                 float maxDistance) const {
    const double directionLength = glm::length(glm::dvec3(direction));
    const glm::dvec3 normalizedDirection = directionLength > 1e-12
        ? glm::dvec3(direction) / directionLength : glm::dvec3(0.0);
    double preciseDistance = 0.0;
    glm::ivec3 preciseFace(0);
    bool hasPreciseHit = false;
    const auto hit = voxelRaycast(
        origin, direction, static_cast<double>(maxDistance),
        [this, &origin, &normalizedDirection, maxDistance,
         &preciseDistance, &preciseFace, &hasPreciseHit](
            const glm::ivec3& blockPos) {
            if (!Config::isValidWorldY(blockPos.y)) return false;
            const BlockId id = getBlock(blockPos.x, blockPos.y, blockPos.z);
            if (id == BlockId::AIR) return false;
            const BlockProperties& props = getBlockProps(id);
            if (props.solid || props.shape==RenderShape::Button || Redstone::native(id) ||
                isTorch(id) || isCrystalCluster(id) ||
                (Plugins::pluginBlock(id)&&Plugins::pluginBlock(id)->selection)) {
                const BlockCollisionBoxes boxes = blockSelectionBoxes(id);
                double nearest = maxDistance + 1.0;
                glm::ivec3 nearestFace(0);
                for (uint8_t i = 0; i < boxes.count; ++i) {
                    double candidateDistance = 0.0;
                    glm::ivec3 candidateFace(0);
                    if (rayIntersectsBlockBounds(origin, normalizedDirection,
                            maxDistance, blockPos, boxes.boxes[i],
                            candidateDistance, candidateFace) &&
                        candidateDistance < nearest) {
                        nearest = candidateDistance;
                        nearestFace = candidateFace;
                    }
                }
                if (nearest > maxDistance) return false;
                preciseDistance = nearest;
                preciseFace = nearestFace;
                hasPreciseHit = true;
                return true;
            }
            return props.shape == RenderShape::Cross ||
                   props.shape == RenderShape::CeilingCross;
        });
    if (!hit) return std::nullopt;
    const double distance = hasPreciseHit ? preciseDistance : hit->distance;
    return RaycastHit{hit->blockPos,
                      hasPreciseHit ? preciseFace : hit->faceNormal,
                      origin + normalizedDirection * distance,
                      distance};
}

bool World::supportsFace(const glm::ivec3& p, FaceDir outward) const {
    if(!generatedAt(p.x,p.z)) return false;
    const BlockId support=getBlock(p.x,p.y,p.z);
    return blockSupportsFace(support,outward);
}
bool World::placeDoor(const glm::ivec3& p, DoorState state) {
    if(!dimensionRules(dimension()).contains(p.y) || !dimensionRules(dimension()).contains(p.y+1) ||
       !generatedAt(p.x,p.z) || !supportsFace(p-glm::ivec3(0,1,0),FaceDir::TOP) ||
       getBlock(p.x,p.y,p.z)!=BlockId::AIR || getBlock(p.x,p.y+1,p.z)!=BlockId::AIR) return false;
    state.upper=false;
    const auto bottom=doorBlock(state);
    state.upper=true;
    auto batch=beginBlockEditBatch();
    batch.setBlock(p,bottom);
    batch.setBlock(p+glm::ivec3(0,1,0),doorBlock(state));
    if(!batch.commit())return false;
    refreshDoorPower(p);
    return true;
}
bool World::setDoorOpen(const glm::ivec3& target, bool open, bool villager) {
    DoorState state;
    if(!decodeDoor(getBlock(target.x,target.y,target.z),state) || !(villager?doorVillagerOpen(state):doorManualOpen(state))) return false;
    const glm::ivec3 bottom=target-glm::ivec3(0,state.upper?1:0,0);
    DoorState upper;
    if(!decodeDoor(getBlock(bottom.x,bottom.y+1,bottom.z),upper) || !upper.upper ||
       !sameDoorFamily(upper,state)) return false;
    if(state.open==open) return true;
    state.upper=false;state.open=open;
    auto batch=beginBlockEditBatch();
    batch.setBlock(bottom,doorBlock(state));
    state.upper=true;
    batch.setBlock(bottom+glm::ivec3(0,1,0),doorBlock(state));
    if(!batch.commit())return false;
    m_interactionSounds.push_back({bottom,false,open,false});
    return true;
}
bool World::interactDoor(const glm::ivec3& p) {
    DoorState state;
    if(!decodeDoor(getBlock(p.x,p.y,p.z),state)) return false;
    if(doorManualOpen(state)) setDoorOpen(p,!state.open);
    return true; // iron doors consume use without placing the held item
}
bool World::placeButton(const glm::ivec3& p, ButtonState state) {
    if(!generatedAt(p.x,p.z) || !dimensionRules(dimension()).contains(p.y) ||
       getBlock(p.x,p.y,p.z)!=BlockId::AIR || !supportsFace(p-faceOffset(state.attachment),state.attachment)) return false;
    state.pressed=false;return placePlayerBlock(p,buttonBlock(state));
}
bool World::activateButton(const glm::ivec3& p) {
    ButtonState state;
    if(!decodeButton(getBlock(p.x,p.y,p.z),state)) return false;
    if(state.pressed) return true;
    state.pressed=true;setBlock(p.x,p.y,p.z,buttonBlock(state));
    updateButtonPower(p,state);
    m_interactionSounds.push_back({p,state.material==DoorMaterial::Iron,true,true});
    return true;
}
void World::updateButtonPower(const glm::ivec3& p, const ButtonState& state) {
    const glm::ivec3 support=p-faceOffset(state.attachment);
    for(uint8_t f=0;f<6;++f) {
        const auto offset=faceOffset(static_cast<FaceDir>(f));
        refreshDoorPower(p+offset);
        refreshDoorPower(support+offset);
    }
}
void World::refreshDoorPower(const glm::ivec3& target) {
    if(m_redstone.phase!=RedstoneWorldState::Phase::Ready && !m_redstone.committingConsumers) {
        m_pendingDoorPower.emplace(target.x,target.y,target.z);return;
    }
    if(!generatedAt(target.x,target.z)) {
        m_pendingDoorPower.emplace(target.x,target.y,target.z);return;
    }
    DoorState state;
    if(!decodeDoor(getBlock(target.x,target.y,target.z),state)) return;
    const glm::ivec3 bottom=target-glm::ivec3(0,state.upper?1:0,0);
    bool powered=false, unknown=false;
    for(int half=0;half<2;++half) {
        bool known=true;
        powered=redstoneReceived(bottom+glm::ivec3(0,half,0),false,known)>0 || powered;
        unknown=unknown || !known;
    }
    if(unknown) {
        m_pendingDoorPower.emplace(bottom.x,bottom.y,bottom.z);
        if(!powered)return; // Unknown neighbors must not cancel a previously live pulse.
    }
    if(powered==state.powered) return;
    const bool changed=state.open!=powered;
    state.powered=powered;state.open=powered;state.upper=false;
    auto batch=beginBlockEditBatch();
    batch.setBlock(bottom,doorBlock(state));
    state.upper=true;
    batch.setBlock(bottom+glm::ivec3(0,1,0),doorBlock(state));
    if(!batch.commit())return;
    if(changed) m_interactionSounds.push_back({bottom,state.material==DoorMaterial::Iron,powered,false});
}
void BlockBehaviorRegistry::onRemoved(World& world,glm::ivec3 p,BlockId id) {
    world.touchTimerChunk(BlockUpdateScheduler::chunk(Redstone::position(p)));
    world.m_dependencies.forget({Redstone::position(p),Redstone::EventKind::Water});
    world.m_dependencies.forget({Redstone::position(p),Redstone::EventKind::Lava});
    world.m_dependencies.forget({Redstone::position(p),Redstone::EventKind::Leaf});
    world.m_dependencies.forget({Redstone::position(p),Redstone::EventKind::Support});
    if(isGravityBlock(id))std::erase(world.m_fallingBlocks,p);
    for(auto kind:{Redstone::EventKind::Button,Redstone::EventKind::Restore,Redstone::EventKind::Gravity,
                   Redstone::EventKind::Support,Redstone::EventKind::Leaf})
        world.m_scheduler.cancelKind(Redstone::position(p),kind);
}
void BlockBehaviorRegistry::onPlaced(World& world,glm::ivec3 p,BlockId id) {
    ButtonState pressed;
    if(decodeButton(id,pressed) && pressed.pressed)
        world.scheduleOrdinary(p,Redstone::EventKind::Button,id,buttonReleaseTicks(pressed));
}
void BlockBehaviorRegistry::onNeighborChanged(World& world,const NeighborChange& change) {
    world.checkSupport(change.target);
}
void BlockBehaviorRegistry::onScheduledTick(World& world,const Redstone::Event& e) {
    const auto p=Redstone::vector(e.position);
    const auto id=static_cast<BlockId>(e.payload);
    if(e.kind==Redstone::EventKind::Gravity) {
        const auto below=world.getLoadedBlock(p.x,p.y-1,p.z);
        if(world.getLoadedBlock(p.x,p.y,p.z)==id && below && !blockCollisionBoxes(*below).count)
            if(std::find(world.m_fallingBlocks.begin(),world.m_fallingBlocks.end(),p)==world.m_fallingBlocks.end())
                world.m_fallingBlocks.push_back(p);
    } else if(e.kind==Redstone::EventKind::Restore) {
        const auto* resource=static_cast<const World&>(world).getBlockEntity(p);
        if(resource && resource->type==BlockEntityType::Resource && resource->resourceBlock==e.payload)
            world.setBlock(p.x,p.y,p.z,id);
    }
}
void World::validateInteractiveNeighbors(const glm::ivec3& p,BlockId previous,BlockId current) {
    for(int i=-1;i<6;++i) {
        const glm::ivec3 q=i<0?p:p+faceOffset(static_cast<FaceDir>(i));
        if(m_notified.insert(Redstone::position(q)).second)m_neighbors.push_back({p,q,previous,current,i});
    }
    drainNeighbors();
}
void World::drainNeighbors() {
    if(m_draining)return;
    m_draining=true;
    if(!m_runningInteractive)m_neighborBudget=Config::NEIGHBOR_BUDGET;
    while(!m_neighbors.empty() && m_neighborBudget) {
        --m_neighborBudget;
        const auto q=m_neighbors.front();m_neighbors.pop_front();
        m_notified.erase(Redstone::position(q.target));
        ++m_naturalStats.supportChecks;
        BlockBehaviorRegistry::onNeighborChanged(*this,q);
    }
    m_draining=false;
}
void World::checkSupport(const glm::ivec3& q, bool resolveLegacyTorch) {
        const auto loadedCell=getLoadedBlock(q.x,q.y,q.z);
        if(!loadedCell || *loadedCell==BlockId::AIR || isFluid(*loadedCell))return;
        if(pistonReserved(q)) {
            scheduleOrdinary(q,Redstone::EventKind::Support,*loadedCell,1);
            return;
        }
        const BlockId id=*loadedCell;
        DoorState door;
        bool invalid=false;
        if (const auto face = attachmentFace(id)) {
            const auto support = q - faceOffset(*face);
            const auto cell = getLoadedBlock(support.x,support.y,support.z);
            if (!cell && dimensionRules(dimension()).contains(support.y)) {
                waitForBoundary(q,Redstone::EventKind::Support,id,
                                {worldToChunkX(support.x),worldToChunkZ(support.z)});
                return;
            }
            invalid = !cell || !supportsAttachment(*cell,id,*face);
            // Do not reattach to a different wall when a live support breaks.
            if (invalid && resolveLegacyTorch && id == BlockId::TORCH) {
                for (auto side : {FaceDir::FRONT,FaceDir::BACK,FaceDir::RIGHT,FaceDir::LEFT}) {
                    const auto wall = q - faceOffset(side);
                    const auto block = getLoadedBlock(wall.x,wall.y,wall.z);
                    if (!block) {
                        waitForBoundary(q,Redstone::EventKind::Support,id,
                                        {worldToChunkX(wall.x),worldToChunkZ(wall.z)});
                        return;
                    }
                    if (supportsAttachment(*block,id,side)) {
                        setBlock(q.x,q.y,q.z,orientedDecoration(id,side));
                        return;
                    }
                }
            }
        } else if(decodeDoor(id,door)) {
            const glm::ivec3 bottom=q-glm::ivec3(0,door.upper?1:0,0);
            invalid=!supportsFace(bottom-glm::ivec3(0,1,0),FaceDir::TOP);
        } else if (isGravityBlock(id)) {
            auto below=getLoadedBlock(q.x,q.y-1,q.z);
            if(below && !blockCollisionBoxes(*below).count)
                scheduleOrdinary(q,Redstone::EventKind::Gravity,id,2);
        }
        const bool needsSoil=!BlockBehaviorRegistry::canSurvive(id,BlockId::AIR);
        const auto soil=needsSoil?getLoadedBlock(q.x,q.y-1,q.z):std::nullopt;
        const bool uprooted=soil && !BlockBehaviorRegistry::canSurvive(id,*soil);
        if(invalid || uprooted) {
            if(gameRules().boolean(GameRuleId::BlockDrops)) {
                if(uprooted) {
                    for(auto drop:getBlockDrops(id,{},uint32_t(WorldGenContext::hashPosition(m_generator.getSeed(),q.x,q.y,q.z))))
                        m_supportDrops.emplace_back(q,drop);
                } else if (const auto item=itemForBlock(id); item!=ItemId::EMPTY) {
                    m_supportDrops.push_back({q,{item,1,0}});
                }
            }
            setBlock(q.x,q.y,q.z,BlockId::AIR);
        }
        if(decodeDoor(id,door)) refreshDoorPower(q);
}
void World::tickInteractiveBlocks(const std::function<bool(const glm::ivec3&)>& arrowPresent) {
    tickInteractiveBlocks(arrowPresent,{});
}
bool World::tickInteractiveBlocks(const std::function<bool(const glm::ivec3&)>& arrowPresent,RedstoneWorkBudget budget) {
    if(!budget.events || !budget.propagation)throw std::invalid_argument("Redstone work budgets must be positive");
    if(m_replicaMode)return true;
    struct Running {bool& flag;~Running(){flag=false;}} running{m_runningInteractive};
    m_runningInteractive=true;
    m_neighborBudget=Config::NEIGHBOR_BUDGET;
    if(!redstoneTickPending()) {
        auto previous=std::move(m_redstone.activeChunks);
        m_redstone.activeChunks.clear();
        for(const auto* chunk:getSimulationChunks()) {
            if(!chunk->generated.load() || chunk->generationInProgress.load() ||
               chunk->lifecycle.load()==Chunk::LifecycleState::Generating ||
               chunk->lifecycle.load()==Chunk::LifecycleState::LocalLighting)continue;
            const auto key=std::pair{chunk->cx,chunk->cz};
            m_redstone.activeChunks.insert(key);
            if(!previous.contains(key))m_redstone.activationChanged(key);
        }
        // A visible chunk may remain resident after leaving the simulation disk.
        // Only changed timer buckets and departing chunks need to be parked.
        for(const auto& key:previous) {
            if(m_redstone.activeChunks.contains(key))continue;
            m_redstone.activationChanged(key);
            if(!m_limitSimulation)continue;
            m_changedTimerChunks.insert(key);
            invalidateLeafColumn(key.first,key.second);
        }
        if(m_limitSimulation) {
            for(const auto& key:m_changedTimerChunks) {
                if(m_redstone.activeChunks.contains(key))continue;
                auto events=m_scheduler.pauseChunk(key.first,key.second,m_currentFluidTick);
                if(events.empty())continue;
                for(auto& e:events)if(m_dependencies.targets.contains({e.position,e.kind})) {
                    m_dependencies.forget({e.position,e.kind});
                    e.due=1;
                }
                m_pausedUpdates.emplace(key,std::move(events));
                m_persistence.markTimers(key.first,key.second);
            }
        }
        m_changedTimerChunks.clear();
        for(const auto& key:m_redstone.activeChunks) {
            if(!m_pausedUpdates.empty()) {
                auto parked=m_pausedUpdates.extract(key);
                if(parked)m_scheduler.resumeChunk(parked.mapped(),m_currentFluidTick);
            }
            if(!m_dependencies.waiting.empty())activateBoundary(key);
        }
        flushDeferredBlockEdits();
        m_redstone.motionView=m_redstone.motions;
        m_redstone.motionRemaining=m_redstone.motions.size();
    }
    if(m_redstone.phase==RedstoneWorldState::Phase::Ready) {
        if(!tickOrdinary(arrowPresent))return false;
        m_redstone.phase=RedstoneWorldState::Phase::Lifecycle;
        if(budget.expired())return false;
    }
    return tickRedstone(budget);
}
World::QueryState World::queryState(int x,int y,int z) const {
    if (!dimensionRules(dimension()).contains(y)) return QueryState::OutsideWorld;
    return chunkState(worldToChunkX(x),worldToChunkZ(z));
}

World::QueryState World::chunkState(int cx,int cz) const {
    const auto* chunk=m_chunks.find(cx,cz);
    if (!chunk || chunk->lifecycle.load()==Chunk::LifecycleState::Warm) return QueryState::Unloaded;
    if (!chunk->generated.load() || chunk->generationInProgress.load() ||
        chunk->lifecycle.load()==Chunk::LifecycleState::Generating ||
        chunk->lifecycle.load()==Chunk::LifecycleState::LocalLighting)
        return QueryState::Loading;
    return QueryState::Known;
}

void World::waitForBoundary(glm::ivec3 p,Redstone::EventKind kind,BlockId id,
                            std::pair<int,int> missing,const Redstone::Event* event) {
    const ChunkDependencyTracker::Target target{Redstone::position(p),kind};
    m_dependencies.forget(target);
    m_dependencies.targets.emplace(target,missing);
    m_dependencies.waiting[missing].insert(target);
    // Keep the instance indexed for cancellation and persistence while asleep.
    m_scheduler.scheduleAt(target.first,kind,UINT64_MAX,uint16_t(id),true,
                           event?event->sequence:0,event?event->identity:0);
    m_persistence.markTimers(worldToChunkX(p.x),worldToChunkZ(p.z));
}

void World::activateBoundary(std::pair<int,int> key) {
    auto group=m_dependencies.waiting.extract(key);
    if(!group)return;
    m_naturalStats.boundaryWakes+=group.mapped().size();
    for(const auto& target:group.mapped()) {
        m_dependencies.targets.erase(target);
        const Redstone::EventKey lookup{target.first,0,target.second};
        const auto* index=m_scheduler.indexFor(lookup);
        if(!index || !index->count(lookup))continue;
        const auto e=index->at(lookup);
        if(e.due==UINT64_MAX)
            m_scheduler.scheduleAt(e.position,e.kind,(e.phase()==2?m_currentFluidTick:m_scheduler.tick())+1,e.payload,true,e.sequence,e.identity);
    }
}

void World::touchTimerChunk(std::pair<int,int> key) {
    // An explicit edit may replace a parked instance before reactivation.
    if(!m_pausedUpdates.empty()) {
        auto paused=m_pausedUpdates.extract(key);
        if(paused)m_scheduler.resumeChunk(paused.mapped(),m_currentFluidTick);
    }
    if(m_limitSimulation && !m_redstone.activeChunks.contains(key))m_changedTimerChunks.insert(key);
}

void World::scheduleOrdinary(glm::ivec3 p,Redstone::EventKind kind,BlockId id,uint32_t delay) {
    touchTimerChunk(BlockUpdateScheduler::chunk(Redstone::position(p)));
    m_dependencies.forget({Redstone::position(p),kind});
    auto& queue=m_scheduler;
    queue.scheduleAt(Redstone::position(p),kind,queue.tick()+delay,static_cast<uint16_t>(id),
                     kind==Redstone::EventKind::Restore);
    m_persistence.markTimers(worldToChunkX(p.x),worldToChunkZ(p.z));
}
void World::scheduleResource(const glm::ivec3& p,BlockId id,uint32_t ticks) {
    m_persistence.scheduleResource(p,id,ticks);
    scheduleOrdinary(p,Redstone::EventKind::Restore,id,ticks);
}
void World::snapshotTimers(int cx,int cz,std::vector<PersistedBlockEntity>& entities,std::vector<SavedBlockTick>& ticks) {
    auto& queue=m_scheduler;
    // The source still owns its voxel until EntityManager consumes the handoff.
    for(const auto p:m_fallingBlocks) {
        if(worldToChunkX(p.x)!=cx || worldToChunkZ(p.z)!=cz)continue;
        const auto* chunk=m_chunks.findUnlocked(cx,cz);
        if(!chunk)continue;
        const auto id=chunk->getBlock(p.x-cx*16,p.y,p.z-cz*16);
        if(isGravityBlock(id))ticks.push_back({static_cast<uint32_t>(p.x-cx*16+(p.z-cz*16)*16+
            (p.y-Config::WORLD_MIN_Y)*256),0,id});
    }
    const auto paused=m_pausedUpdates.find({cx,cz});
    const bool warm=paused!=m_pausedUpdates.end();
    for(const auto& e:warm?paused->second:queue.chunkEvents(cx,cz)) {
        const auto p=e.position;
        const auto index=static_cast<uint32_t>(p.x-cx*16+(p.z-cz*16)*16+(p.y-Config::WORLD_MIN_Y)*256);
        const auto now=e.phase()==2?m_currentFluidTick:queue.tick();
        const auto remaining=static_cast<uint32_t>(e.due==UINT64_MAX?1:warm?e.due:e.due>now?e.due-now:0);
        if(e.kind==Redstone::EventKind::Support) {
            ticks.push_back({index,remaining,static_cast<BlockId>(e.payload),true,e.sequence,e.identity});
            continue;
        }
        if(e.kind==Redstone::EventKind::Gravity &&
           std::find(m_fallingBlocks.begin(),m_fallingBlocks.end(),Redstone::vector(p))!=m_fallingBlocks.end())continue;
        if(e.phase()==2 || e.kind==Redstone::EventKind::Gravity || e.kind==Redstone::EventKind::Leaf) {
            const auto block=e.phase()==1?static_cast<BlockId>(e.payload):
                e.kind==Redstone::EventKind::Water?BlockId::WATER:BlockId::LAVA;
            ticks.push_back({index,remaining,block,false,e.sequence,e.identity});
            continue;
        }
        auto it=std::find_if(entities.begin(),entities.end(),[&](const auto& v){return v.localIndex==index;});
        if(it!=entities.end()) {
            it->value.timerSequence=e.sequence;
            it->value.timerGeneration=e.identity;
            if(e.kind==Redstone::EventKind::Button)it->value.buttonRemaining=static_cast<uint16_t>(remaining);
            if(e.kind==Redstone::EventKind::Restore)it->value.resourceRemaining=remaining;
        }
    }
}
bool World::tickOrdinary(const std::function<bool(const glm::ivec3&)>& arrowPresent) {
    using K=Redstone::EventKind;
    auto& queue=m_scheduler;
    const auto start=std::chrono::steady_clock::now();
    drainNeighbors();
    if(!m_ordinary.pending) {
        m_ordinary.remaining=Config::BLOCK_TICK_BUDGET;
        m_ordinary.gravity=Config::GRAVITY_BUDGET;
    }
    size_t& work=m_ordinary.remaining;
    size_t& gravity=m_ordinary.gravity;
    size_t leaves=Config::LEAF_BUDGET;
    const auto now=queue.tick()+1;
    LeafDistanceSystem canopy;
    if(!m_ordinary.pending && m_threadPool && m_threadPool->threadCount()>1 &&
       queue.due(K::Gravity,now) && gameRules().integer(GameRuleId::RandomTickSpeed)) {
        std::map<LeafSection,std::vector<Redstone::Position>> targets;
        queue.visitOrdinary(now,work,[&](const auto& event) {
            if(event.kind!=K::Leaf)return;
            const auto key=leafSection(event.position);
            const auto cached=m_leafPaths.find(key);
            if(cached==m_leafPaths.end() || !cached->second.contains(event.position))
                targets[key].push_back(event.position);
        });
        std::vector<LeafSection> keys;
        for(const auto& [key,cells]:targets) {
            const auto [cx,cz,sy]=key;
            if(cells.size()>=16 && m_redstone.activeChunks.contains({cx,cz}))keys.push_back(key);
            if(keys.size()>=8)break;
        }
        if(keys.size()>=2) {
            std::vector<LeafDistanceSystem::Region> regions(keys.size());
            for(size_t i=0;i<keys.size();++i) {
                const auto [cx,cz,sy]=keys[i];
                const auto* chunk=m_chunks.find(cx,cz);
                if(chunk)regions[i].revision=chunk->copySection(sy,regions[i].blocks);
            }
            const auto allowance=leaves/(2*keys.size());
            ParallelRead::run(m_threadPool,keys.size(),1,[&](size_t i) {
                if(regions[i].revision)regions[i].solve(allowance);
            });
            for(size_t i=0;i<keys.size();++i) {
                const auto& result=regions[i];
                leaves-=result.expanded;
                m_naturalStats.leafNodes+=result.expanded;
                const auto [cx,cz,sy]=keys[i];
                const auto* chunk=m_chunks.find(cx,cz);
                if(!chunk || chunk->blockRevision()!=result.revision)continue;
                for(auto p:targets.at(keys[i])) {
                    const int local=p.x-cx*16+(p.z-cz*16)*16+(p.y-Config::WORLD_MIN_Y-sy*16)*256;
                    if(const auto distance=result.distance[local])m_leafPaths[keys[i]][p]=distance;
                }
            }
        }
    }
    // Keep delayed work indexed while the rest of the phase runs. Replacing
    // the cell later in this tick must still cancel its delayed checks.
    const auto defer=[&](const Redstone::Event& e) {
        queue.scheduleAt(e.position,e.kind,now+1,e.payload,false,e.sequence,e.identity);
        ++queue.stats.deferred;
    };
    while(m_ordinary.current || (work && queue.due(K::Gravity,now))) {
        if(!m_ordinary.current) {
            --work;
            m_ordinary.current=queue.pop(K::Gravity);
        }
        const auto e=*m_ordinary.current;
        m_ordinary.current.reset();
        m_persistence.markTimers(worldToChunkX(e.position.x),worldToChunkZ(e.position.z));
        const auto p=Redstone::vector(e.position);
        const auto cell=getLoadedBlock(p.x,p.y,p.z);
        if(!cell || pistonReserved(p) || (e.kind==K::Gravity && !gravity)){defer(e);continue;}
        const auto id=static_cast<BlockId>(e.payload);
        if(e.kind==K::Leaf) {
            if(*cell!=id || m_persistence.persistentLeaf(p) || !gameRules().integer(GameRuleId::RandomTickSpeed))continue;
            const auto section=leafSection(e.position);
            const auto paths=m_leafPaths.find(section);
            if(paths!=m_leafPaths.end() && paths->second.contains(e.position)) {
                ++m_naturalStats.leafHits;
                continue;
            }
            const auto before=leaves;
            const auto distance=canopy.distance(*this,p,leaves);
            m_naturalStats.leafNodes+=before-leaves;
            if(!distance) {
                if(!leaves) {
                    // Retry only this bounded six-step search in a fresh slice.
                    // Never charge another ordinary event or advance logical time.
                    m_ordinary.current=e;
                    m_ordinary.pending=true;
                    queue.stats.elapsedNs+=std::chrono::duration_cast<std::chrono::nanoseconds>(
                        std::chrono::steady_clock::now()-start).count();
                    return false;
                }
                if(canopy.dependency)waitForBoundary(p,K::Leaf,id,*canopy.dependency,&e);
            } else if(*distance<=6) {
                // Only retain a witnessed connection. Absence or an unloaded
                // border is never reused as evidence for decay.
                m_leafPaths[section][e.position]=static_cast<uint8_t>(*distance);
            } else {
                setBlock(p.x,p.y,p.z,BlockId::AIR);
                const auto random=WorldGenContext::hashPosition(m_generator.getSeed()^now,p.x,p.y,p.z);
                if(gameRules().boolean(GameRuleId::BlockDrops))
                    for(auto drop:getBlockDrops(id,{},uint32_t(random)))m_supportDrops.emplace_back(p,drop);
            }
        } else if(e.kind==K::Support) {
            canopy.nodes.clear();
            if(*cell==id)checkSupport(p,true);
        } else if(e.kind==K::Gravity || e.kind==K::Restore) {
            if(e.kind==K::Restore)canopy.nodes.clear();
            if(e.kind==K::Gravity)--gravity;
            BlockBehaviorRegistry::onScheduledTick(*this,e);
        } else if(e.kind==K::Button) {
            ButtonState button;
            if(*cell!=id || !decodeButton(id,button) || !button.pressed)continue;
            if(buttonArrowTrigger(button) && arrowPresent(p)) {
                scheduleOrdinary(p,K::Button,id,buttonReleaseTicks(button)+1);
                continue;
            }
            button.pressed=false;setBlock(p.x,p.y,p.z,buttonBlock(button));
            updateButtonPower(p,button);
            m_interactionSounds.push_back({p,button.material==DoorMaterial::Iron,false,true});
        }
    }
    if(queue.due(K::Gravity,now))++queue.stats.deferred;
    queue.stats.elapsedNs+=std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now()-start).count();
    m_ordinary.pending=false;
    return true;
}
void World::activateButtonsAtArrow(const glm::dvec3& arrow) {
    const glm::ivec3 cell(glm::floor(arrow));
    for(int y=-1;y<=1;++y) for(int z=-1;z<=1;++z) for(int x=-1;x<=1;++x) {
        const glm::ivec3 p=cell+glm::ivec3(x,y,z);
        if(!generatedAt(p.x,p.z)) continue;
        ButtonState state;
        if(!decodeButton(getBlock(p.x,p.y,p.z),state) || !buttonArrowTrigger(state)) continue;
        state.pressed=false;
        const auto box=blockSelectionBoxes(buttonBlock(state)).boxes[0];
        const glm::dvec3 local=arrow-glm::dvec3(p);
        if(glm::all(glm::greaterThanEqual(local,glm::dvec3(box.min)-.03)) &&
           glm::all(glm::lessThanEqual(local,glm::dvec3(box.max)+.03))) activateButton(p);
    }
}

void World::flushDeferredBlockEdits() {
    if(redstoneTickPending())throw std::logic_error("Deferred edits require a completed circuit tick");
    auto edits=std::move(m_redstone.externalEdits);m_redstone.externalEdits.clear();
    for(const auto& edit:edits)setBlock(edit.first.x,edit.first.y,edit.first.z,edit.second);
}
