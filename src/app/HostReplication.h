#pragma once

#include "network/ChunkProtocol.h"
#include "network/StateProtocol.h"

#include <functional>
#include <set>

class GuestRegistry;
class Player;
class ITransactionSource;
class WorldStreaming;
struct DimensionSimulation;
struct LanPlayerRuntime;
namespace Lan { class Host; }

// Room-scoped history. Per-peer cursors live with the admitted player so
// disconnecting and reusing a peer ID cannot inherit a previous stream.
class HostReplication {
public:
    HostReplication(Lan::Host& transport, GuestRegistry& registry)
        : host(transport), guests(registry) {}

    void observe(ITransactionSource& world, DimensionId id);
    void clear() { journal.clear(); pending.clear(); }
    static void requestChunk(LanPlayerRuntime& guest, const Lan::Bytes& payload);
    static void beginTravel(LanPlayerRuntime& guest);

    void visiblePlayers(DimensionId id, std::vector<Lan::PlayerView>& result) const;
    void updateInterests(DimensionId id, WorldStreaming& world, std::optional<glm::ivec3> anchor) const;
    void publishTransactions(DimensionId id, DimensionSimulation& runtime);

    struct Frame {
        double now;
        DimensionId dimension;
        const std::string& nickname;
        const Player& player;
        const FishingView& fishing;
        glm::vec3 sleepFacing;
        const GameRuleSet& rules;
        Difficulty difficulty;
        uint32_t dayDuration;
        const std::map<uint32_t, std::pair<uint32_t, uint32_t>>& timePolicies;
        std::function<DimensionSimulation&(DimensionId)> runtimeFor;
    };
    void sendSnapshots(const Frame& frame);

private:
    Lan::Host& host;
    GuestRegistry& guests;
    Lan::ChunkJournal journal;
    using ChunkGroup = std::set<std::pair<int, int>>;
    std::map<DimensionId, std::vector<ChunkGroup>> pending;

    void sendStates(const Frame& frame);
    void sendEntities(const Frame& frame);
    void sendChunks(const Frame& frame);
};
