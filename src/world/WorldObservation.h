#pragma once

#include "world/WorldAccess.h"
#include <span>
#include "world/PistonMotion.h"
#include "world/RedstoneScheduler.h"

class IWorldScene : public virtual IBlockView, public ILightSampler {
public:
    virtual std::span<const Chunk* const> getActiveChunks() const = 0;
    virtual const NetherGenerator& netherTerrain() const = 0;
    virtual const std::vector<Redstone::PistonMotion>& pistonMotions() const = 0;
    virtual std::optional<IActorWorld::RaycastHit> raycast(
        const glm::dvec3&, const glm::vec3&, float) const = 0;
    virtual bool isGeneratedAt(int, int) const = 0;
    virtual bool replicaMode() const = 0;
    virtual bool hasModifiedChunks() const = 0;
    virtual glm::dvec3 findSafeSpawn(int maximumRadius = 512) const = 0;
#ifdef MINECRAFTC_HEAVEN_TEST_QUERIES
    virtual bool isHeaven() const = 0;
#endif
};

class IWorldDiagnostics {
public:
    virtual ~IWorldDiagnostics() = default;
    struct NaturalStats {
        uint64_t leafNodes=0,leafHits=0,boundaryWakes=0,supportChecks=0;
        uint64_t batchWrites=0,batchChanges=0,batchSkipped=0;
    };
    virtual const NaturalStats& naturalStats() const = 0;
    virtual const BlockUpdateScheduler::Stats& updateStats() const = 0;
    virtual const BlockUpdateScheduler::Trace& simulationTrace() const = 0;
    virtual size_t timerPressure(int, int) const = 0;
    virtual size_t queuedUpdates() const = 0;
    virtual size_t boundaryWaitCount() const = 0;
    virtual uint64_t randomDraws() const = 0;
    virtual uint64_t circuitGraphVisits() const = 0;
    virtual uint64_t topologyHits() const = 0;
    virtual uint64_t topologyBuilds() const = 0;
};
