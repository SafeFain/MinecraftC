#pragma once

#include "network/GameplayProtocol.h"
#include "network/LodSubscriptions.h"
#include "network/PistonProtocol.h"

#include <deque>
#include <map>
#include <optional>
#include <set>

// The control and bulk channels advance independently. Only authority state
// opens an epoch. Action sequence numbers span travel but reset on reconnect.
class ReplicaStream {
public:
    struct Range {
        DimensionId dimension;
        int x, z, radius;
        bool contains(const Lan::ChunkAddress& address) const;
    };

    void reset();
    uint64_t epoch() const { return current; }
    void begin(uint64_t epoch);
    bool acceptEntities(uint64_t epoch, uint64_t tick);

    void enqueue(Lan::Message message);
    std::optional<Lan::Message> take();
    std::optional<Lan::BlockTransaction> assemble(const Lan::Bytes& fragment);
    Lan::ReplicaLodSubscriptions& lod() { return subscriptions; }

    uint64_t revision(const Lan::ChunkAddress& address) const;
    void installed(const Lan::ChunkAddress& address, uint64_t revision);
    void invalidate(const Lan::ChunkAddress& address);
    void retain(const Range& range);
    bool needsRequest(const Lan::ChunkAddress& address) const;
    void requested(const Lan::ChunkAddress& address);

    bool pending() const { return !actions.empty(); }
    bool queue(Lan::GameAction action);
    std::optional<Lan::GameAction> nextAction(const InventoryWindowView& window) const;
    void sent(uint64_t sequence);
    bool acknowledge(uint64_t sequence);

private:
    struct Bulk { uint64_t epoch; Lan::Message message; };
    uint64_t current = 0, entityTick = 0;
    std::deque<Bulk> terrain;
    size_t bytes = 0;
    Lan::BlockTransactionAssembler assembler;
    Lan::ReplicaLodSubscriptions subscriptions;
    std::map<Lan::ChunkAddress, uint64_t> revisions;
    std::set<Lan::ChunkAddress> recovery;
    uint64_t sequence = 0, inFlight = 0;
    std::deque<Lan::GameAction> actions;
};
