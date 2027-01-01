#pragma once

#include "world/BiomeBlockLogic.h"
#include "world/BlockTimeline.h"
#include "world/WorldObservation.h"
#include "world/EditScope.h"
#include "world/SimulationExecutor.h"
#include <deque>
#include <functional>

class ChunkStore;
class WorldPersistence;
class ISimulationWorld;

class BlockUpdateSystem {
    using LeafSection = std::tuple<int,int,int>;
    std::map<LeafSection,std::map<Redstone::Position,uint8_t>> m_leafPaths;
    static LeafSection leafSection(Redstone::Position);
    std::deque<NeighborChange> m_neighbors;
    std::set<Redstone::Position> m_notified;
    bool m_draining = false;
    size_t m_budget = Config::NEIGHBOR_BUDGET;
    struct OrdinaryWork {
        bool pending=false;
        size_t remaining=0,gravity=0;
        std::optional<Redstone::Event> current;
    } ordinary;

public:
    struct Actions {
        const std::function<bool(const glm::ivec3&)>& arrowPresent;
        std::function<void(glm::ivec3, ItemStack)> drop;
        std::function<void(glm::ivec3)> check;
        std::vector<glm::ivec3>& falling;
        std::function<void(glm::ivec3, BlockId, uint32_t)> retry;
        std::function<void(glm::ivec3, const ButtonState&)> release;
    };

    struct SupportResult {
        enum class Action { None, Wait, Retry, Fall, RefreshDoor };
        Action action = Action::None;
        BlockId block = BlockId::AIR;
        std::pair<int, int> chunk{};
    };

    static SupportResult checkSupport(ISimulationWorld&, glm::ivec3, bool resolveLegacyTorch,
        std::vector<std::pair<glm::ivec3, ItemStack>>& drops);
    void invalidateLeafColumn(int cx,int cz);
    void invalidateCanopy(glm::ivec3);
    void beginSlice() { m_budget = Config::NEIGHBOR_BUDGET; }
    bool pending() const { return ordinary.pending; }
    bool hasCurrent() const { return ordinary.current.has_value(); }
    void notify(NeighborChange change) {
        if (m_notified.insert(Redstone::position(change.target)).second)
            m_neighbors.push_back(change);
    }
    template<class Check>
    void drain(bool interactive, Check check) {
        if (m_draining) return;
        FlagScope draining(m_draining);
        if (!interactive) beginSlice();
        while (!m_neighbors.empty() && m_budget) {
            --m_budget;
            const auto target = m_neighbors.front().target;
            m_neighbors.pop_front();
            m_notified.erase(Redstone::position(target));
            check(target);
        }
    }
    bool advance(ISimulationWorld&, BlockTimeline&, WorldPersistence&, ChunkStore&,
                 SimulationExecutor&, IWorldDiagnostics::NaturalStats&, const Actions&);
};
