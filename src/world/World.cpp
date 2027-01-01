#include "game/BlockLoot.h"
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
#include "Config.h"
#include "world/BlockStorage.h"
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

void World::retireChunkUnlocked(Chunk& chunk, bool keepWarm) {
    m_circuits.invalidate();
    const int cx = chunk.cx;
    const int cz = chunk.cz;
    m_updates.invalidateLeafColumn(cx,cz);
    m_circuits.retireRedstoneChunkUnlocked(cx,cz,keepWarm);
    if (m_timeline.retire({cx,cz}, m_currentFluidTick, [&](const auto& e) {
        if (e.kind != Redstone::EventKind::Button) return;
        if (auto* state = const_cast<BlockEntity*>(m_persistence.getBlockEntityUnlocked(Redstone::vector(e.position))))
            state->buttonRemaining = static_cast<uint16_t>(e.due);
    })) m_persistence.markTimers(cx,cz);

    // The streamer holds the chunk-store lock. Persist the live chunk before
    // releasing its GPU mesh or erasing any in-memory save bookkeeping.
    m_persistence.saveOverrides(cx, cz);
    m_persistence.saveBlockEntities(cx, cz, !keepWarm);
    releaseRetiringMesh(chunk);
    if (keepWarm) {
        chunk.markDirty();
        chunk.lifecycle = Chunk::LifecycleState::Warm;
        return;
    }
    m_timeline.discard({cx,cz});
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
    m_circuits.invalidate();
    m_persistence.applySavedOverridesUnlocked(cx, cz);
    m_persistence.loadBlockEntities(cx, cz);
    auto pending=m_persistence.pendingTicks.extract({cx,cz});
    if(pending)touchTimerChunk({cx,cz});
    if(pending)for(const auto& t:pending.mapped()) {
        const glm::ivec3 p{cx*16+int(t.index%16),Config::WORLD_MIN_Y+int(t.index/256),cz*16+int(t.index/16%16)};
        using K=Redstone::EventKind;
        const auto kind=t.support?K::Support:isGravityBlock(t.block)?K::Gravity:isLeafBlock(t.block, m_content.state())?
            K::Leaf:t.block==BlockId::WATER?K::Water:K::Lava;
        const auto now=kind>=K::Water?m_currentFluidTick:m_timeline.events().tick();
        m_timeline.events().scheduleAt(Redstone::position(p),kind,now+t.remaining,static_cast<uint16_t>(t.block),
                               false,t.sequence,t.generation);
    }
    m_persistence.forEachOverrideInChunkUnlocked(cx,cz,[&](uint32_t index,BlockId id){
        const glm::ivec3 position{cx*16+int(index%16),Config::WORLD_MIN_Y+int(index/256),cz*16+int((index/16)%16)};
        const auto entity=m_persistence.getBlockEntityUnlocked(position);
        ButtonState button;
        if (isGravityBlock(id) || attachmentFace(id, m_content.state()))
            if(!m_timeline.events().hasScheduledTick({Redstone::position(position),0,Redstone::EventKind::Support}))
                scheduleOrdinary(position,Redstone::EventKind::Support,id,1);
        if(entity && (entity->type==BlockEntityType::Resource ||
                      (entity->type==BlockEntityType::Button && decodeButton(id,button, m_content.state()) && button.pressed))) {
            const bool resource=entity->type==BlockEntityType::Resource;
            touchTimerChunk({cx,cz});
            m_timeline.events().scheduleAt(Redstone::position(position),
                resource?Redstone::EventKind::Restore:Redstone::EventKind::Button,
                m_timeline.events().tick()+(resource?entity->resourceRemaining:entity->buttonRemaining),
                resource?entity->resourceBlock:static_cast<uint16_t>(id),false,
                entity->timerSequence,entity->timerGeneration);
        }
        m_circuits.registerRedstone(position,id,false,entity?&entity->circuitState:nullptr);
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
        if (i >= layer && supportsAttachment(BlockId(it[-layer]),BlockId::TORCH,FaceDir::TOP, m_content.state())) continue;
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
    if(m_timeline.isLimited() && m_runningInteractive && !m_timeline.window().contains({cx,cz}))return std::nullopt;
    if(m_circuits.diagnostics().evaluating && redstoneTickPending() && !m_timeline.window().count({cx,cz}))return std::nullopt;
    if(!m_circuits.diagnostics().evaluating && !m_runningInteractive && !m_edit.committing()) {
        const auto before=m_circuits.diagnostics().committedBefore.find({worldX,worldY,worldZ});
        if(before!=m_circuits.diagnostics().committedBefore.end())return before->second;
    }
    return chunk->getBlock(worldX-cx*Config::CHUNK_SIZE_X,worldY,
                           worldZ-cz*Config::CHUNK_SIZE_Z);
}

BlockId World::getBlock(int worldX, int worldY, int worldZ) const {
    if(!m_circuits.diagnostics().evaluating && !m_runningInteractive && !m_edit.committing()) {
        const auto before=m_circuits.diagnostics().committedBefore.find({worldX,worldY,worldZ});
        if(before!=m_circuits.diagnostics().committedBefore.end())return before->second;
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
    const auto alias=m_content.state().extensions.legacyStructureAliases.find(static_cast<uint32_t>(type));
    if(alias!=m_content.state().extensions.legacyStructureAliases.end()) {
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
    if (const auto face = attachmentFace(id, m_content.state())) {
        const auto q = p - faceOffset(*face);
        const auto support = getLoadedBlock(q.x,q.y,q.z);
        if (!support || !supportsAttachment(*support,id,*face, m_content.state())) return false;
        const auto old = getLoadedBlock(p.x,p.y,p.z);
        if (!old) return false;
        const auto* behavior = Plugins::blockBehavior(*old, m_content.state());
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
    if(isLeafBlock(id, m_content.state()))m_persistence.protectLeaf(p);
    return true;
}

void World::setBlock(int worldX, int worldY, int worldZ, BlockId id) {
    if(redstoneTickPending() && !m_runningInteractive && !m_edit.committing()) {
        m_circuits.defer({worldX,worldY,worldZ},id);return;
    }
    setBlockInternal(worldX,worldY,worldZ,id,true);
}

bool World::placeBed(const glm::ivec3& foot, BedDirection direction) {
    const glm::ivec3 head = foot + bedDirectionOffset(direction);
    if (!dimensionRules(dimension()).contains(foot.y) || !dimensionRules(dimension()).contains(head.y) ||
        !generatedAt(foot.x, foot.z) || !generatedAt(head.x, head.z) ||
        getBlock(foot.x, foot.y, foot.z) != BlockId::AIR ||
        getBlock(head.x, head.y, head.z) != BlockId::AIR ||
        !isFullCollisionBlock(getBlock(foot.x, foot.y - 1, foot.z), m_content.state()) ||
        !isFullCollisionBlock(getBlock(head.x, head.y - 1, head.z), m_content.state())) {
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
    if(!m_edit.committing() && pistonReserved({worldX,worldY,worldZ}))return;
    if (m_replicaMode || !Config::isValidWorldY(worldY) || !dimensionRules(dimension()).contains(worldY)) return;
    if(dimensionRules(dimension()).ultrawarm && isWater(id))id=BlockId::AIR;
    const BlockId previous = getBlock(worldX, worldY, worldZ);
    if (previous == id) return;
    if(redstoneTickPending())m_circuits.remember(Redstone::Position{worldX,worldY,worldZ},previous);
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
    const auto revision = chunk->blockRevision();
    m_edit.recordWrite(cx,cz,revision,localIndex,id,recordOverride);
    if (m_edit.collect(position,previous,id,recordOverride,revision)) return;
    finishBlockChange(position,previous,id,recordOverride);
    if (!m_edit.committing() && !m_edit.paired()) m_edit.publishWrites();
}

void World::finishBlockChange(const glm::ivec3& position,BlockId previous,BlockId id,bool recordOverride,uint64_t revision) {
    if(isLeafBlock(previous, m_content.state()) || isLeafBlock(id, m_content.state()) || BlockBehaviorRegistry::trunk(previous) ||
       BlockBehaviorRegistry::trunk(id))m_updates.invalidateCanopy(position);
    const int worldX=position.x,worldY=position.y,worldZ=position.z;
    const int cx=worldToChunkX(worldX),cz=worldToChunkZ(worldZ);
    const int lx=worldX-cx*16,lz=worldZ-cz*16;
    const auto localIndex=static_cast<uint32_t>(lx+lz*16+Config::worldYToStorageY(worldY)*256);
    auto* chunk=m_chunks.find(cx,cz);
    if(m_edit.committing() && !m_circuits.diagnostics().publishing)invalidateTogether(cx,cz);
    const bool fluidMutation=isFluid(id)||(isFluid(previous)&&id==BlockId::AIR);
    onRemoved(position,previous);
    onPlaced(position,id);
    m_edit.publishRevision(*chunk, position, fluidMutation, m_currentFluidTick,
                           !m_fluidBatchActive && (!revision || m_circuits.diagnostics().publishing));
    if (m_fluidBatchActive) m_fluidMutations.push_back({position, previous, id});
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
        if(gameRules().boolean(GameRuleId::BlockDrops))m_supportDrops.push_back({position,{itemForBlock(previous, m_content.state()),1,0}});
    }
    m_circuits.redstoneChanged(position,previous,id);
    if(!m_edit.paired() && Redstone::native(previous)) {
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
                if(gameRules().boolean(GameRuleId::BlockDrops))m_supportDrops.push_back({base,{itemForBlock(*baseId, m_content.state()),1,0}});
                setBlock(base.x,base.y,base.z,BlockId::AIR);
            }
        }
    }
    DoorState oldDoor, newDoor;
    if (!m_edit.paired() && decodeDoor(previous,oldDoor, m_content.state()) &&
        (!decodeDoor(id,newDoor, m_content.state()) || !sameDoorFamily(newDoor,oldDoor) || newDoor.upper!=oldDoor.upper)) {
        const glm::ivec3 partner=position+glm::ivec3(0,oldDoor.upper?-1:1,0);
        DoorState other;
        if(decodeDoor(getBlock(partner.x,partner.y,partner.z),other, m_content.state()) &&
           sameDoorFamily(other,oldDoor) && other.upper!=oldDoor.upper)
            setBlockInternal(partner.x,partner.y,partner.z,BlockId::AIR,recordOverride);
    }
    ButtonState oldButton;
    if(decodeButton(previous,oldButton, m_content.state())) updateButtonPower(position,oldButton);
    if (!m_edit.paired()) validateInteractiveNeighbors(position,previous,id);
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
    if(m_timeline.isLimited() && m_fluidBatchActive && !m_timeline.window().contains({cx,cz}))return false;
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
            const BlockProperties& props = getBlockProps(id, m_content.state());
            if (props.solid || props.shape==RenderShape::Button || Redstone::native(id) ||
                isTorch(id) || isCrystalCluster(id) ||
                (Plugins::pluginBlock(id, m_content.state())&&Plugins::pluginBlock(id, m_content.state())->selection)) {
                const BlockCollisionBoxes boxes = blockSelectionBoxes(id, m_content.state());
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
    return blockSupportsFace(support,outward, m_content.state());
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
    if(!decodeDoor(getBlock(target.x,target.y,target.z),state, m_content.state()) || !(villager?doorVillagerOpen(state, m_content.state()):doorManualOpen(state, m_content.state()))) return false;
    const glm::ivec3 bottom=target-glm::ivec3(0,state.upper?1:0,0);
    DoorState upper;
    if(!decodeDoor(getBlock(bottom.x,bottom.y+1,bottom.z),upper, m_content.state()) || !upper.upper ||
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
    if(!decodeDoor(getBlock(p.x,p.y,p.z),state, m_content.state())) return false;
    if(doorManualOpen(state, m_content.state())) setDoorOpen(p,!state.open);
    return true; // iron doors consume use without placing the held item
}
bool World::placeButton(const glm::ivec3& p, ButtonState state) {
    if(!generatedAt(p.x,p.z) || !dimensionRules(dimension()).contains(p.y) ||
       getBlock(p.x,p.y,p.z)!=BlockId::AIR || !supportsFace(p-faceOffset(state.attachment),state.attachment)) return false;
    state.pressed=false;return placePlayerBlock(p,buttonBlock(state));
}
bool World::activateButton(const glm::ivec3& p) {
    ButtonState state;
    if(!decodeButton(getBlock(p.x,p.y,p.z),state, m_content.state())) return false;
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
    if(m_circuits.pending() && !m_circuits.diagnostics().committingConsumers) {
        m_circuits.deferDoor(target);return;
    }
    if(!generatedAt(target.x,target.z)) {
        m_circuits.deferDoor(target);return;
    }
    DoorState state;
    if(!decodeDoor(getBlock(target.x,target.y,target.z),state, m_content.state())) return;
    const glm::ivec3 bottom=target-glm::ivec3(0,state.upper?1:0,0);
    bool powered=false, unknown=false;
    for(int half=0;half<2;++half) {
        bool known=true;
        powered=redstoneReceived(bottom+glm::ivec3(0,half,0),false,known)>0 || powered;
        unknown=unknown || !known;
    }
    if(unknown) {
        m_circuits.deferDoor(bottom);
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
void World::onRemoved(glm::ivec3 p,BlockId id) {
    touchTimerChunk(BlockUpdateScheduler::chunk(Redstone::position(p)));
    m_timeline.forget({Redstone::position(p),Redstone::EventKind::Water});
    m_timeline.forget({Redstone::position(p),Redstone::EventKind::Lava});
    m_timeline.forget({Redstone::position(p),Redstone::EventKind::Leaf});
    m_timeline.forget({Redstone::position(p),Redstone::EventKind::Support});
    if(isGravityBlock(id))std::erase(m_fallingBlocks,p);
    for(auto kind:{Redstone::EventKind::Button,Redstone::EventKind::Restore,Redstone::EventKind::Gravity,
                   Redstone::EventKind::Support,Redstone::EventKind::Leaf})
        m_timeline.events().cancelKind(Redstone::position(p),kind);
}
void World::onPlaced(glm::ivec3 p,BlockId id) {
    ButtonState pressed;
    if(decodeButton(id,pressed, m_content.state()) && pressed.pressed)
        scheduleOrdinary(p,Redstone::EventKind::Button,id,buttonReleaseTicks(pressed, m_content.state()));
}
void World::validateInteractiveNeighbors(const glm::ivec3& p,BlockId previous,BlockId current) {
    for(int i=-1;i<6;++i) {
        const glm::ivec3 q=i<0?p:p+faceOffset(static_cast<FaceDir>(i));
        m_updates.notify({p,q,previous,current,i});
    }
    drainNeighbors();
}
void World::drainNeighbors() {
    m_updates.drain(m_runningInteractive, [&](glm::ivec3 target) {
        ++m_naturalStats.supportChecks;
        checkSupport(target);
    });
}

bool World::tickOrdinary(const std::function<bool(const glm::ivec3&)>& arrowPresent) {
    drainNeighbors();
    return m_updates.advance(*this, m_timeline, m_persistence, m_chunks, m_executor, m_naturalStats, {
        arrowPresent,
        [this](auto p, ItemStack drop) { m_supportDrops.emplace_back(p, drop); },
        [this](auto p) { checkSupport(p, true); },
        m_fallingBlocks,
        [this](auto p, auto id, auto delay) { scheduleOrdinary(p, Redstone::EventKind::Button, id, delay); },
        [this](auto p, const ButtonState& button) {
            updateButtonPower(p, button);
            m_interactionSounds.push_back({p,button.material==DoorMaterial::Iron,false,true});
        }
    });
}
void World::checkSupport(const glm::ivec3& position, bool resolveLegacyTorch) {
    const auto result = m_updates.checkSupport(*this, position, resolveLegacyTorch, m_supportDrops);
    using Action = BlockUpdateSystem::SupportResult::Action;
    switch (result.action) {
    case Action::Wait:
        waitForBoundary(position, Redstone::EventKind::Support, result.block, result.chunk);
        break;
    case Action::Retry:
        scheduleOrdinary(position, Redstone::EventKind::Support, result.block, 1);
        break;
    case Action::Fall:
        scheduleOrdinary(position, Redstone::EventKind::Gravity, result.block, 2);
        break;
    case Action::RefreshDoor:
        refreshDoorPower(position);
        break;
    case Action::None:
        break;
    }
}

void World::tickInteractiveBlocks(const std::function<bool(const glm::ivec3&)>& arrowPresent) {
    tickInteractiveBlocks(arrowPresent,{});
}
bool World::tickInteractiveBlocks(const std::function<bool(const glm::ivec3&)>& arrowPresent,RedstoneWorkBudget budget) {
    if(!budget.events || !budget.propagation)throw std::invalid_argument("Redstone work budgets must be positive");
    if(m_replicaMode)return true;
    struct Running {bool& flag;~Running(){flag=false;}} running{m_runningInteractive};
    m_runningInteractive=true;
    m_updates.beginSlice();
    if(!redstoneTickPending()) {
        std::set<std::pair<int,int>> next;
        for(const auto* chunk:getSimulationChunks()) {
            if(!chunk->generated.load() || chunk->generationInProgress.load() ||
               chunk->lifecycle.load()==Chunk::LifecycleState::Generating ||
               chunk->lifecycle.load()==Chunk::LifecycleState::LocalLighting)continue;
            const auto key=std::pair{chunk->cx,chunk->cz};
            next.insert(key);
        }
        m_timeline.select(std::move(next),
            [&](auto key) { m_circuits.activationChanged(key); },
            [&](auto key) { m_updates.invalidateLeafColumn(key.first, key.second); });
        m_naturalStats.boundaryWakes += m_timeline.updateWindow(m_currentFluidTick, [&](auto key) {
            m_persistence.markTimers(key.first, key.second);
        });
        flushDeferredBlockEdits();
        m_pistons.beginTick();
    }
    if(!m_circuits.pending()) {
        if(!tickOrdinary(arrowPresent))return false;
        m_circuits.begin();
        if(budget.expired())return false;
    }
    return m_circuits.advance(budget);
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
    m_timeline.wait(Redstone::position(p), kind, uint16_t(id), missing, event);
    m_persistence.markTimers(worldToChunkX(p.x),worldToChunkZ(p.z));
}

void World::touchTimerChunk(std::pair<int,int> key) {
    m_timeline.touch(key, m_currentFluidTick);
}

void World::scheduleOrdinary(glm::ivec3 p,Redstone::EventKind kind,BlockId id,uint32_t delay) {
    touchTimerChunk(BlockUpdateScheduler::chunk(Redstone::position(p)));
    m_timeline.forget({Redstone::position(p),kind});
    auto& queue=m_timeline.events();
    queue.scheduleAt(Redstone::position(p),kind,queue.tick()+delay,static_cast<uint16_t>(id),
                     kind==Redstone::EventKind::Restore);
    m_persistence.markTimers(worldToChunkX(p.x),worldToChunkZ(p.z));
}
void World::scheduleResource(const glm::ivec3& p,BlockId id,uint32_t ticks) {
    m_persistence.scheduleResource(p,id,ticks);
    scheduleOrdinary(p,Redstone::EventKind::Restore,id,ticks);
}
void World::snapshotTimers(int cx,int cz,std::vector<PersistedBlockEntity>& entities,std::vector<SavedBlockTick>& ticks) {
    auto& queue=m_timeline.events();
    // The source still owns its voxel until EntityManager consumes the handoff.
    for(const auto p:m_fallingBlocks) {
        if(worldToChunkX(p.x)!=cx || worldToChunkZ(p.z)!=cz)continue;
        const auto* chunk=m_chunks.findUnlocked(cx,cz);
        if(!chunk)continue;
        const auto id=chunk->getBlock(p.x-cx*16,p.y,p.z-cz*16);
        if(isGravityBlock(id))ticks.push_back({static_cast<uint32_t>(p.x-cx*16+(p.z-cz*16)*16+
            (p.y-Config::WORLD_MIN_Y)*256),0,id});
    }
    const auto* paused=m_timeline.parked({cx,cz});
    const bool warm=paused!=nullptr;
    for(const auto& e:warm?*paused:queue.chunkEvents(cx,cz)) {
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
void World::activateButtonsAtArrow(const glm::dvec3& arrow) {
    const glm::ivec3 cell(glm::floor(arrow));
    for(int y=-1;y<=1;++y) for(int z=-1;z<=1;++z) for(int x=-1;x<=1;++x) {
        const glm::ivec3 p=cell+glm::ivec3(x,y,z);
        if(!generatedAt(p.x,p.z)) continue;
        ButtonState state;
        if(!decodeButton(getBlock(p.x,p.y,p.z),state, m_content.state()) || !buttonArrowTrigger(state, m_content.state())) continue;
        state.pressed=false;
        const auto box=blockSelectionBoxes(buttonBlock(state), m_content.state()).boxes[0];
        const glm::dvec3 local=arrow-glm::dvec3(p);
        if(glm::all(glm::greaterThanEqual(local,glm::dvec3(box.min)-.03)) &&
           glm::all(glm::lessThanEqual(local,glm::dvec3(box.max)+.03))) activateButton(p);
    }
}

void World::flushDeferredBlockEdits() {
    if(redstoneTickPending())throw std::logic_error("Deferred edits require a completed circuit tick");
    auto edits=m_circuits.takeEdits();
    for(const auto& edit:edits)setBlock(edit.first.x,edit.first.y,edit.first.z,edit.second);
}

World::World(ContentContext content, uint64_t seed, WorldType type, DimensionId id,
             Plugins::GenerationConfig generation)
    : m_content(std::move(content)), m_chunks(m_content),
      m_generator(seed, type, id, std::move(generation), m_content) {
    m_lighting.setSkyLight(dimensionRules(id).skyLight);
    m_persistence.snapshotTimers=[this](int x,int z,auto& out,auto& ticks){snapshotTimers(x,z,out,ticks);};
    m_persistence.setContainerChangeCallback([this](glm::ivec3 p){notifyContainerChanged(p);});
}

void World::resetBlocks(uint64_t newSeed, WorldType worldType, DimensionId dimension,
                              Plugins::GenerationConfig config) {
    m_chunks.withUnique([&](ChunkStore& store) {
        store.clearUnlocked();
    });
    m_fluids.clear();
    m_timeline = BlockTimeline{};
    m_circuits.reset(); m_pistons.clear();
    m_naturalStats={};m_updates = BlockUpdateSystem{};
    m_edit.reset(); m_runningInteractive=false;
    m_fluidBatchActive = false;
    m_fluidMutations.clear();
    m_uniqueFluidMutations.clear();
    m_fluidLightingPositions.clear();
    m_fluidMutationIndices.clear();
    m_currentFluidTick = 0;
    m_replicaMode = false;
    m_persistence.clear();
    m_supportDrops.clear(); m_fallingBlocks.clear();
    m_interactionSounds.clear();
    m_simulation.clear();
    m_lighting.reset();
    m_lighting.setSkyLight(dimensionRules(dimension).skyLight);
    // Placement-new: WorldGenerator contains reference members (Noise&),
    // so move assignment is deleted. Reconstruct in-place.
    m_generator.~WorldGenerator();
    new (&m_generator) WorldGenerator(newSeed, worldType, dimension,std::move(config), m_content);
    if (!m_replicaMode) m_pistons.restore();
}

void World::generateChunk(int cx, int cz) {
    auto& chunk = *m_chunks.get(cx, cz);
    if (chunk.generated) return;
    // The synchronous path has no streamer to consume the structure callback.
    // Keep metadata only for this column. Check the final voxel after overrides.
    using Pending = RegionGenerationData::PendingBlock;
    std::vector<Pending> nativeEntities;
    m_generator.generate(chunk, {}, {}, [&](int x, int y, int z, BlockId id,
                                             StructureLootProfile loot, uint64_t seed) {
        if ((id == BlockId::CHEST || id == BlockId::FURNACE) &&
            worldToChunkX(x) == cx && worldToChunkZ(z) == cz)
            nativeEntities.push_back({x,y,z,id,true,true,loot,seed});
    });
    chunk.captureBaseSnapshot();
    chunk.generated = true;
    chunk.lifecycle = Chunk::LifecycleState::Resident;
    m_chunks.withUnique([&](ChunkStore&) {
        applySavedChunkDataUnlocked(cx, cz);
        const auto install = [&](const Pending& entry) {
            if (!entry.needsBlockEntity) return;
            const int x = entry.worldX - chunk.worldX(), z = entry.worldZ - chunk.worldZ();
            if (chunk.getBlock(x,entry.worldY,z) != entry.id) return;
            const auto index = static_cast<uint32_t>(x + Config::CHUNK_SIZE_X *
                (z + Config::CHUNK_SIZE_Z * Config::worldYToStorageY(entry.worldY)));
            registerGeneratedBlockEntityUnlocked(cx,cz,index,entry.id,entry.lootProfile,
                                                 entry.lootSeed,&entry);
        };
        // Final decorations (including Nether structures) take precedence.
        for (const auto& entry : chunk.pluginStructures) install(entry);
        for (const auto& entry : nativeEntities) install(entry);
        scheduleLoadedTorchesUnlocked(chunk);
    });
    m_chunks.rebuildActiveChunks(cx, cz);
    m_lighting.markDirty();
    m_lighting.rebuild();
}

bool World::unloadChunk(int cx, int cz) {
    if (chunkPinned(cx, cz) || redstoneTickPending()) return false;
    bool retired = false;
    m_chunks.withUnique([&](ChunkStore& store) {
        if (Chunk* chunk = store.findUnlocked(cx, cz)) {
            retireChunkUnlocked(*chunk, false);
            retired = true;
        }
    });
    if (retired) {
        m_chunks.rebuildActiveChunks(cx, cz);
        m_lighting.markDirty();
        m_lighting.rebuild();
    }
    return retired;
}

void World::changeReplicaMode(bool enabled) {
    if(m_replicaMode!=enabled) {
        m_circuits.reset(); m_pistons.clear();
        m_timeline.clearWindow();
        m_edit.reset(); m_runningInteractive=false;
    }
    m_replicaMode = enabled;
}

void World::touchRedstoneOre(const glm::ivec3& p) {
    const auto id=getLoadedBlock(p.x,p.y,p.z);
    if(id && Redstone::native(*id) && Redstone::ore(Redstone::nativeSlot(*id)) && !Redstone::litOre(*id))
        setBlock(p.x,p.y,p.z,static_cast<BlockId>(unsigned(*id)+2));
}
bool World::placeRedstone(const glm::ivec3& p,BlockId id) {
    const auto state=Redstone::blockState(id);if(!state)return false;
    if(!dimensionRules(dimension()).contains(p.y) || getLoadedBlock(p.x,p.y,p.z)!=BlockId::AIR)return false;
    if (Redstone::thin(state->kind)) return placePlayerBlock(p,id);
    setBlock(p.x,p.y,p.z,id);return true;
}
bool World::interactRedstone(const glm::ivec3& p) {
    touchRedstoneOre(p);
    const auto queued=m_circuits.diagnostics().externalEdits.find(Redstone::position(p));
    auto state=Redstone::blockState(queued==m_circuits.diagnostics().externalEdits.end()?getBlock(p.x,p.y,p.z):queued->second);if(!state)return false;
    switch(state->kind) {
        case Redstone::Kind::Lever:case Redstone::Kind::Comparator:case Redstone::Kind::Dust:state->alternate=!state->alternate;break;
        case Redstone::Kind::Repeater:state->delay=static_cast<uint8_t>(state->delay%4+1);break;
        default:return false;
    }
    setBlock(p.x,p.y,p.z,Redstone::block(*state));
    m_interactionSounds.push_back({p,false,state->alternate,true});return true;
}

bool World::applyExplosion(const std::vector<glm::ivec3>& positions) {
    auto batch = beginBlockEditBatch(BlockEditMode::Explosion);
    for (const auto& p : positions) batch.setBlock(p, BlockId::AIR);
    return batch.commit();
}
