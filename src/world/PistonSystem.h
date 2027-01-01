#pragma once
#include "world/PistonMotion.h"
#include "world/Block.h"
#include "game/Item.h"
#include <functional>
#include <map>
#include <utility>

class ChunkStore;
class ISimulationWorld;
class IBlockStorage;
class WorldPersistence;
class BlockMutationService;
class FluidScheduler;

class PistonSystem {
    ISimulationWorld& world;
    WorldPersistence& m_persistence;
    ChunkStore& m_chunks;
    BlockMutationService& m_edit;
    FluidScheduler& m_fluids;
    IBlockStorage* m_saveStore = nullptr;
    std::function<void(glm::ivec3,ItemStack)> drop;
    std::function<void(glm::ivec3,bool)> sound;

    struct State {
        size_t motionCursor=0, motionRemaining=0, requestCursor=0;
        std::vector<Redstone::PistonMotion> motionView;
        std::vector<std::pair<Redstone::Position,bool>> pistonRequests;
        std::vector<Redstone::PistonMotion> motions;
        std::map<Redstone::Position,uint64_t> reservations;
        std::vector<Redstone::PistonSweep> sweeps;
        uint64_t nextMotion=0;
    } data;
    bool startPiston(Redstone::Position,bool);
public:
    PistonSystem(ISimulationWorld& view, WorldPersistence& persistence, ChunkStore& chunks,
                 BlockMutationService& edits, FluidScheduler& fluids,
                 std::function<void(glm::ivec3,ItemStack)> onDrop,
                 std::function<void(glm::ivec3,bool)> onSound)
        : world(view), m_persistence(persistence), m_chunks(chunks), m_edit(edits),
          m_fluids(fluids), drop(std::move(onDrop)), sound(std::move(onSound)) {}

    void bind(IBlockStorage* store) { m_saveStore = store; }
    void clear() { data = {}; }
    void restore();
    void beginTick() {
        data.motionView = data.motions;
        data.motionRemaining = data.motions.size();
    }
    bool scan(size_t& work);
    void request(Redstone::Position p, bool extending) { data.pistonRequests.emplace_back(p, extending); }
    bool advance(size_t& work, const std::function<void(Redstone::Position)>& enqueue);
    void finishTick() { data.motionView.clear(); }
    const auto& visible(bool pending) const { return pending ? data.motionView : data.motions; }
    auto takeSweeps() { return std::exchange(data.sweeps, {}); }
    void installReplica(std::vector<Redstone::PistonMotion> motions) { data.motions = std::move(motions); }
    bool pistonReserved(const glm::ivec3&) const;
    bool chunkPinned(int, int, bool replica) const;
    std::vector<BlockCollisionBox> collisionBoxesAt(const glm::ivec3&, bool pending) const;
};
