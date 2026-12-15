#include "plugins/ContentQueries.h"
#include "plugins/GenerationValidation.h"
#include "world/World.h"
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
    m_redstone=RedstoneWorldState{};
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
    Config::WORLD_SEED = newSeed;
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

void World::retireChunkUnlocked(Chunk& chunk, bool keepWarm) {
    m_redstone.dirty=true;m_redstone.propagation.reset();m_redstone.graph.reset();
    const int cx = chunk.cx;
    const int cz = chunk.cz;
    retireRedstoneChunkUnlocked(cx,cz,keepWarm);
    auto& queue=m_redstone.scheduler;
    auto& paused=m_pausedUpdates[{cx,cz}];
    for(auto e:queue.chunkEvents(cx,cz)) {
        queue.eraseEvent(e);
        const auto now=e.phase()==2?m_currentFluidTick:queue.tick();
        e.due=e.due>now?e.due-now:0;
        paused.push_back(e);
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
    m_redstone.dirty=true;m_redstone.propagation.reset();m_redstone.graph.reset();
    m_persistence.applySavedOverridesUnlocked(cx, cz);
    m_persistence.loadBlockEntities(cx, cz);
    auto pending=m_persistence.pendingTicks.extract({cx,cz});
    if(pending)for(const auto& t:pending.mapped()) {
        const glm::ivec3 p{cx*16+int(t.index%16),Config::WORLD_MIN_Y+int(t.index/256),cz*16+int(t.index/16%16)};
        if(t.support)scheduleOrdinary(p,Redstone::EventKind::Support,t.block,t.remaining);
        else if(isGravityBlock(t.block))scheduleOrdinary(p,Redstone::EventKind::Gravity,t.block,t.remaining);
        else if(isLeafBlock(t.block))scheduleOrdinary(p,Redstone::EventKind::Leaf,t.block,t.remaining);
        else m_redstone.scheduler.scheduleAt(Redstone::position(p),t.block==BlockId::WATER?
            Redstone::EventKind::Water:Redstone::EventKind::Lava,m_currentFluidTick+t.remaining);
    }
    m_persistence.forEachOverrideInChunkUnlocked(cx,cz,[&](uint32_t index,BlockId id){
        const glm::ivec3 position{cx*16+int(index%16),Config::WORLD_MIN_Y+int(index/256),cz*16+int((index/16)%16)};
        const auto entity=m_persistence.getBlockEntityUnlocked(position);
        ButtonState button;
        const auto circuit=Redstone::blockState(id);
        if(isGravityBlock(id) || decodeButton(id,button) || isGrindstone(id) ||
           (circuit && Redstone::thin(circuit->kind)))
            if(!m_redstone.scheduler.hasScheduledTick({Redstone::position(position),0,Redstone::EventKind::Support}))
                scheduleOrdinary(position,Redstone::EventKind::Support,id,1);
        if(entity && entity->type==BlockEntityType::Button && decodeButton(id,button) && button.pressed)
            scheduleOrdinary(position,Redstone::EventKind::Button,id,entity->buttonRemaining);
        if(entity && entity->type==BlockEntityType::Resource)
            scheduleOrdinary(position,Redstone::EventKind::Restore,
                static_cast<BlockId>(entity->resourceBlock),entity->resourceRemaining);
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

void World::placePlayerBlock(glm::ivec3 p,BlockId id) {
    if(id==BlockId::SUNFLOWER_BOTTOM) {
        applyBlockTransaction({{Redstone::position(p),id},{{p.x,p.y+1,p.z},BlockId::SUNFLOWER_TOP}});
        return;
    }
    setBlock(p.x,p.y,p.z,id);
    if(isLeafBlock(id) && getLoadedBlock(p.x,p.y,p.z)==id)m_persistence.protectLeaf(p);
}

void BlockBehaviorRegistry::onRandomTick(World& world,glm::ivec3 p,BlockId id,uint32_t,size_t& budget) {
    if(!isLeafBlock(id) || world.getLoadedBlock(p.x,p.y,p.z)!=id || world.m_persistence.persistentLeaf(p) || world.pistonReserved(p))return;
    // Random selection authorizes one check. Read the neighborhood at execution
    // so that reconnecting a branch before the next tick prevents decay.
    world.scheduleOrdinary(p,Redstone::EventKind::Leaf,id,1);
    if(budget)--budget;
}

namespace {
std::optional<int> leafDistance(World& world,glm::ivec3 p,size_t& budget) {
    // Six face steps can reach a trunk. An unavailable branch is inconclusive.
    std::set<Redstone::Position> seen{Redstone::position(p)};
    std::vector<glm::ivec3> layer{p};
    for(int distance=1;distance<=6 && !layer.empty();++distance) {
        std::vector<glm::ivec3> next;
        for(auto q:layer) {
            if(!budget)return std::nullopt;
            --budget;
            for(int i=0;i<6;++i) {
                const auto n=q+faceOffset(static_cast<FaceDir>(i));
                if(!dimensionRules(world.dimension()).contains(n.y) || !seen.insert(Redstone::position(n)).second)continue;
                const auto b=world.getLoadedBlock(n.x,n.y,n.z);
                if(!b)return std::nullopt;
                if(BlockBehaviorRegistry::trunk(*b))return distance;
                if(isLeafBlock(*b))next.push_back(n);
            }
        }
        layer.swap(next);
    }
    return 7;
}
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
    applyBlockTransaction({{Redstone::position(foot),bedBlock(BedPart::Foot,direction)},
                           {Redstone::position(head),bedBlock(BedPart::Head,direction)}});
    return true;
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
    // Flow depth is reconstructed from persisted sources and terrain. Keeping
    // it out of overrides prevents waterfalls from turning into huge saves.
    setBlockInternal(position.x,position.y,position.z,id,false);
}

void World::setBlockInternal(int worldX, int worldY, int worldZ, BlockId id,
                             bool recordOverride) {
    if(!m_pistonCommit && pistonReserved({worldX,worldY,worldZ}))return;
    if (m_replicaMode || !Config::isValidWorldY(worldY) || !dimensionRules(dimension()).contains(worldY)) return;
    if(dimensionRules(dimension()).ultrawarm && isWater(id))id=BlockId::AIR;
    // Flowing/falling states are derived simulation output. Even public
    // placement calls must not turn them into persisted overrides; only
    // source states and ordinary player blocks belong in saves.
    if (isDerivedFluidState(id)) recordOverride = false;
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

void World::finishBlockChange(const glm::ivec3& position,BlockId previous,BlockId id,bool recordOverride,uint64_t revision) {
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
        m_lighting.updateLightingAt(position);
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
    if(const auto state=Redstone::blockState(previous);state && Redstone::thin(state->kind) && isFluid(id)) {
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
    applyBlockTransaction({{Redstone::position(p),bottom},{{p.x,p.y+1,p.z},doorBlock(state)}});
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
    m_pairMutation=true;
    setBlock(bottom.x,bottom.y,bottom.z,doorBlock(state));
    state.upper=true;setBlock(bottom.x,bottom.y+1,bottom.z,doorBlock(state));
    m_pairMutation=false;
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
    state.pressed=false;setBlock(p.x,p.y,p.z,buttonBlock(state));return true;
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
    m_pairMutation=true;
    setBlock(bottom.x,bottom.y,bottom.z,doorBlock(state));
    state.upper=true;setBlock(bottom.x,bottom.y+1,bottom.z,doorBlock(state));
    m_pairMutation=false;
    if(changed) m_interactionSounds.push_back({bottom,state.material==DoorMaterial::Iron,powered,false});
}
void BlockBehaviorRegistry::onRemoved(World& world,glm::ivec3 p,BlockId id) {
    if(isGravityBlock(id))std::erase(world.m_fallingBlocks,p);
    for(auto kind:{Redstone::EventKind::Button,Redstone::EventKind::Restore,Redstone::EventKind::Gravity,
                   Redstone::EventKind::Support,Redstone::EventKind::Leaf})
        world.m_redstone.scheduler.cancelKind(Redstone::position(p),kind);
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
    } else if(e.kind==Redstone::EventKind::Restore)world.setBlock(p.x,p.y,p.z,id);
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
        BlockBehaviorRegistry::onNeighborChanged(*this,q);
    }
    m_draining=false;
}
void World::checkSupport(const glm::ivec3& q) {
        const auto loadedCell=getLoadedBlock(q.x,q.y,q.z);
        if(!loadedCell || *loadedCell==BlockId::AIR || isFluid(*loadedCell))return;
        if(pistonReserved(q)) {
            scheduleOrdinary(q,Redstone::EventKind::Support,*loadedCell,1);
            return;
        }
        const BlockId id=*loadedCell;
        DoorState door; ButtonState button;
        bool invalid=false;
        if(const auto circuit=Redstone::blockState(id);circuit && Redstone::thin(circuit->kind)) {
            const auto direction=(circuit->kind==Redstone::Kind::Lever || circuit->kind==Redstone::Kind::Torch)?circuit->facing:Redstone::Face::Up;
            const auto support=q-Redstone::vector(Redstone::offset(direction));
            const auto cell=getLoadedBlock(support.x,support.y,support.z);
            if(!cell) {
                scheduleOrdinary(q,Redstone::EventKind::Support,id,20);
                return;
            }
            invalid=!blockSupportsFace(*cell,static_cast<FaceDir>(direction));
        } else if(decodeDoor(id,door)) {
            const glm::ivec3 bottom=q-glm::ivec3(0,door.upper?1:0,0);
            invalid=!supportsFace(bottom-glm::ivec3(0,1,0),FaceDir::TOP);
        } else if (isGrindstone(id)) {
            const auto state = grindstoneState(id);
            const auto outward = state / 4 == 0 ? glm::ivec3(0,1,0) : state / 4 == 2 ? glm::ivec3(0,-1,0) : bedDirectionOffset(static_cast<BedDirection>(state % 4));
            const auto support = q - outward;
            const auto loaded = getLoadedBlock(support.x,support.y,support.z);
            if (loaded) invalid = !isFullCollisionBlock(*loaded);
            else scheduleOrdinary(q,Redstone::EventKind::Support,id,20);
        } else if (isGravityBlock(id)) {
            auto below=getLoadedBlock(q.x,q.y-1,q.z);
            if(below && !blockCollisionBoxes(*below).count)
                scheduleOrdinary(q,Redstone::EventKind::Gravity,id,2);
        } else if(decodeButton(id,button)) {
            const auto support=q-faceOffset(button.attachment);
            const auto cell=getLoadedBlock(support.x,support.y,support.z);
            if(!cell) {
                scheduleOrdinary(q,Redstone::EventKind::Support,id,20);
                return;
            }
            invalid=!blockSupportsFace(*cell,button.attachment);
        } else if(const auto* behavior=Plugins::blockBehavior(id)) {
            if(behavior->support){const auto offset=glm::ivec3(0,behavior->support==2?1:-1,0);const auto support=getLoadedBlock(q.x,q.y+offset.y,q.z);
                if(support)invalid=!blockSupportsFace(*support,behavior->support==2?FaceDir::BOTTOM:FaceDir::TOP);}
            if(behavior->fields&MC_BLOCK_SUBSTRATE){const auto soil=getLoadedBlock(q.x,q.y-1,q.z);if(soil)invalid=invalid||!supportsBiomePlant(id,*soil);}
        }
        const bool needsSoil=!BlockBehaviorRegistry::canSurvive(id,BlockId::AIR);
        const auto soil=needsSoil?getLoadedBlock(q.x,q.y-1,q.z):std::nullopt;
        const bool uprooted=soil && !BlockBehaviorRegistry::canSurvive(id,*soil);
        if(invalid || uprooted) {
            if(gameRules().boolean(GameRuleId::BlockDrops)) {
                if(uprooted) {
                    for(auto drop:getBlockDrops(id,{},uint32_t(WorldGenContext::hashPosition(Config::WORLD_SEED,q.x,q.y,q.z))))
                        m_supportDrops.emplace_back(q,drop);
                } else m_supportDrops.push_back({q,{itemForBlock(id),1,0}});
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
        flushDeferredBlockEdits();
        m_redstone.activeChunks.clear();
        for(const auto* chunk:getSimulationChunks())if(chunk->generated.load())m_redstone.activeChunks.emplace(chunk->cx,chunk->cz);
        m_redstone.motionView=m_redstone.motions;
        m_redstone.motionRemaining=m_redstone.motions.size();
    }
    if(m_redstone.phase==RedstoneWorldState::Phase::Ready) {
        tickOrdinary(arrowPresent);
        m_redstone.phase=RedstoneWorldState::Phase::Lifecycle;
    }
    return tickRedstone(budget);
}
void World::scheduleOrdinary(glm::ivec3 p,Redstone::EventKind kind,BlockId id,uint32_t delay) {
    auto& queue=m_redstone.scheduler;
    queue.scheduleAt(Redstone::position(p),kind,queue.tick()+delay,static_cast<uint16_t>(id),
                     kind==Redstone::EventKind::Restore);
    m_persistence.markTimers(worldToChunkX(p.x),worldToChunkZ(p.z));
}
void World::scheduleResource(const glm::ivec3& p,BlockId id,uint32_t ticks) {
    m_persistence.scheduleResource(p,id,ticks);
    scheduleOrdinary(p,Redstone::EventKind::Restore,id,ticks);
}
void World::snapshotTimers(int cx,int cz,std::vector<PersistedBlockEntity>& entities,std::vector<SavedBlockTick>& ticks) {
    auto& queue=m_redstone.scheduler;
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
        const auto remaining=static_cast<uint32_t>(warm?e.due:e.due>now?e.due-now:0);
        if(e.kind==Redstone::EventKind::Support) {
            ticks.push_back({index,remaining,static_cast<BlockId>(e.payload),true});
            continue;
        }
        if(e.kind==Redstone::EventKind::Gravity &&
           std::find(m_fallingBlocks.begin(),m_fallingBlocks.end(),Redstone::vector(p))!=m_fallingBlocks.end())continue;
        if(e.phase()==2 || e.kind==Redstone::EventKind::Gravity || e.kind==Redstone::EventKind::Leaf) {
            const auto block=e.phase()==1?static_cast<BlockId>(e.payload):
                e.kind==Redstone::EventKind::Water?BlockId::WATER:BlockId::LAVA;
            ticks.push_back({index,remaining,block});
            continue;
        }
        auto it=std::find_if(entities.begin(),entities.end(),[&](const auto& v){return v.localIndex==index;});
        if(it!=entities.end()) {
            if(e.kind==Redstone::EventKind::Button)it->value.buttonRemaining=static_cast<uint16_t>(remaining);
            if(e.kind==Redstone::EventKind::Restore)it->value.resourceRemaining=remaining;
        }
    }
}
void World::tickOrdinary(const std::function<bool(const glm::ivec3&)>& arrowPresent) {
    using K=Redstone::EventKind;
    auto& queue=m_redstone.scheduler;
    const auto start=std::chrono::steady_clock::now();
    for(auto it=m_pausedUpdates.begin();it!=m_pausedUpdates.end();) {
        const auto key=it->first;
        if(!m_redstone.activeChunks.count(key)){++it;continue;}
        for(auto e:it->second) {
            queue.scheduleAt(e.position,e.kind,e.due+(e.phase()==2?m_currentFluidTick:queue.tick()),e.payload);

        }
        it=m_pausedUpdates.erase(it);
    }
    drainNeighbors();
    size_t work=Config::BLOCK_TICK_BUDGET, gravity=Config::GRAVITY_BUDGET, leaves=Config::LEAF_BUDGET;
    const auto now=queue.tick()+1;
    std::vector<Redstone::Event> deferred;
    while(work && queue.due(K::Gravity,now)) {
        --work;
        const auto e=queue.pop(K::Gravity);
        m_persistence.markTimers(worldToChunkX(e.position.x),worldToChunkZ(e.position.z));
        const auto p=Redstone::vector(e.position);
        const auto cell=getLoadedBlock(p.x,p.y,p.z);
        if(!cell || pistonReserved(p) || (e.kind==K::Gravity && !gravity)){deferred.push_back(e);continue;}
        const auto id=static_cast<BlockId>(e.payload);
        if(e.kind==K::Leaf) {
            if(*cell!=id || m_persistence.persistentLeaf(p) || !gameRules().integer(GameRuleId::RandomTickSpeed))continue;
            const auto distance=leafDistance(*this,p,leaves);
            if(!distance) {
                if(!leaves)deferred.push_back(e);
                else scheduleOrdinary(p,K::Leaf,id,20);
            } else if(*distance==7) {
                setBlock(p.x,p.y,p.z,BlockId::AIR);
                const auto random=WorldGenContext::hashPosition(Config::WORLD_SEED^now,p.x,p.y,p.z);
                if(gameRules().boolean(GameRuleId::BlockDrops))
                    for(auto drop:getBlockDrops(id,{},uint32_t(random)))m_supportDrops.emplace_back(p,drop);
            }
        } else if(e.kind==K::Support) {
            if(*cell==id)checkSupport(p);
        } else if(e.kind==K::Gravity || e.kind==K::Restore) {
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
    for(const auto& e:deferred)queue.scheduleAt(e.position,e.kind,now+1,e.payload);
    queue.stats.deferred+=deferred.size()+queue.due(K::Gravity,now);
    for(const auto& entry:queue.timerChunks)
        m_persistence.markTimers(entry.first.first,entry.first.second);
    queue.stats.elapsedNs+=std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now()-start).count();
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
