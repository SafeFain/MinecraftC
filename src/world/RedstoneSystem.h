#pragma once

#include "world/RedstoneWorldState.h"
#include "world/PistonSystem.h"
#include "world/SimulationExecutor.h"

class BlockTimeline;

// Owns signal evaluation, including cursors retained across work slices.
class RedstoneSystem {
    RedstoneWorldState m_redstone;
    ISimulationWorld& world;
    BlockTimeline& m_timeline;
    WorldPersistence& m_persistence;
    BlockMutationService& m_edit;
    PistonSystem& pistons;
    SimulationExecutor& m_executor;
    std::function<void(const glm::ivec3&)> refreshDoorPower;
    std::function<bool(int,int)> generatedAt;
    std::function<void(uint64_t,glm::ivec3)> m_cycleWarning;
    std::set<std::tuple<int,int,int>> m_pendingDoorPower;

    uint8_t redstoneOutput(const glm::ivec3&,Redstone::Face,bool,bool&) const;
    uint8_t redstoneConducted(const glm::ivec3&,bool,bool&) const;
    void publishRedstone(Redstone::Position,const Redstone::State&);
    void notifyRedstoneObservers(Redstone::Position);
    bool settle(size_t& work);

public:
    RedstoneSystem(ISimulationWorld& view, BlockTimeline& timeline, WorldPersistence& persistence,
                   BlockMutationService& edits, PistonSystem& motion, SimulationExecutor& executor,
                   std::function<void(const glm::ivec3&)> refresh, std::function<bool(int,int)> available)
        : world(view), m_timeline(timeline), m_persistence(persistence), m_edit(edits),
          pistons(motion), m_executor(executor), refreshDoorPower(std::move(refresh)),
          generatedAt(std::move(available)) {}

    void reset() { m_redstone = {}; m_pendingDoorPower.clear(); }
    void onCycle(std::function<void(uint64_t,glm::ivec3)> notify) { m_cycleWarning = std::move(notify); }
    void invalidate() {
        m_redstone.fullGraph = m_redstone.dirty = true;
        m_redstone.propagation.reset();
        m_redstone.graph.reset();
    }
    void retireRedstoneChunkUnlocked(int,int,bool);
    void registerRedstone(const glm::ivec3&,BlockId,bool,const std::vector<uint8_t>* saved=nullptr);
    void redstoneChanged(const glm::ivec3&,BlockId,BlockId);
    uint8_t redstoneReceived(const glm::ivec3&,bool,bool&) const;
    void deferDoor(glm::ivec3 p) { m_pendingDoorPower.emplace(p.x,p.y,p.z); }
    bool pending() const { return m_redstone.phase != RedstoneWorldState::Phase::Ready; }
    void begin() { m_redstone.phase = RedstoneWorldState::Phase::Lifecycle; }
    bool advance(RedstoneWorkBudget);
    const auto& diagnostics() const { return m_redstone; }
    void activationChanged(std::pair<int,int> key) { m_redstone.activationChanged(key); }
    void containerChanged(Redstone::Position p) { m_redstone.containerChanged(p); }
    void remember(Redstone::Position p, BlockId id) { m_redstone.committedBefore.emplace(p,id); }
    void defer(Redstone::Position p, BlockId id) { m_redstone.externalEdits[p]=id; }
    auto takeEdits() { return std::exchange(m_redstone.externalEdits, {}); }
    void appendIgnitions(std::vector<glm::ivec3>& out) {
        out.insert(out.end(),m_redstone.ignitions.begin(),m_redstone.ignitions.end());
        m_redstone.ignitions.clear();
    }
};
