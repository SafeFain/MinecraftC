#include "world/World.h"

#include "plugins/GenerationValidation.h"
#include "game/DimensionRules.h"
#include "threading/ThreadPool.h"
#include "world/WorldStorage.h"

WorldBlocks::WorldBlocks()
    : m_generator(Config::WORLD_SEED, WorldType::Normal,
                  DimensionId::Overworld) {
    m_persistence.snapshotTimers=[this](int x,int z,auto& out,auto& ticks){snapshotTimers(x,z,out,ticks);};
    m_persistence.setContainerChangeCallback([this](glm::ivec3 p){notifyContainerChanged(p);});
}

World::World()
    : WorldStreaming(*this, m_chunks, m_generator),
      WorldPresentation(*this, m_chunks) {
    m_lod.reset(&m_generator);
}

void World::resetForNewSeed(
    uint64_t newSeed, WorldType worldType, DimensionId dimension,Plugins::GenerationConfig config) {
    if(dimension!=DimensionId::Overworld&&config==Plugins::GenerationConfig{})
        config=Plugins::dimensionContent(dimension).generation;
    Plugins::validateGeneration(config,static_cast<uint32_t>(dimension));
    if (workers()) workers()->waitIdle();
    m_meshes.releaseAllMeshes();
    m_lod.reset(nullptr);
    // Flush the streaming cache lane while chunk snapshots are still owned by
    // the store; the next world must not inherit a half-written cache chain.
    m_streamer.clear();
    m_streamer.setExternalSnapshots(false);
    m_streamer.setRenderDistanceLimit(std::numeric_limits<int>::max());
    resetBlocks(newSeed, worldType, dimension, std::move(config));
    m_lod.reset(&m_generator);
}

void WorldBlocks::resetBlocks(uint64_t newSeed, WorldType worldType, DimensionId dimension,
                              Plugins::GenerationConfig config) {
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
    if(m_saveStore && !m_replicaMode) {
        m_redstone.motions=m_saveStore->loadPistonMotions();
        for(const auto& motion:m_redstone.motions) {
            m_redstone.nextMotion=std::max(m_redstone.nextMotion,motion.id);
            for(const auto& edit:motion.edits())if(!m_redstone.reservations.emplace(edit.first,motion.id).second)throw std::runtime_error("Overlapping piston journal entries");
        }
    }
}

World::~World() {
    if (workers()) workers()->waitIdle();
    m_meshes.releaseAllMeshes();
    m_lod.releaseGpuMeshes();
}

void World::setReplicaMode(bool enabled) {
    changeReplicaMode(enabled);
    m_streamer.setExternalSnapshots(enabled);
    m_streamer.setRenderDistanceLimit(enabled ? 16 : std::numeric_limits<int>::max());
}
