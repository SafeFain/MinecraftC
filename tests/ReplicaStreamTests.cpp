#include "app/ReplicaStream.h"

#include <iostream>
#include <stdexcept>

namespace {
void require(bool ok, const char* message) {
    if (!ok) throw std::runtime_error(message);
}

Lan::Message fragment(uint64_t epoch) {
    Lan::Writer prefix;
    prefix.u8(2);
    prefix.u64(epoch);
    return {Lan::MessageType::BlockTransaction, epoch, std::move(prefix.bytes)};
}

void travel() {
    ReplicaStream stream;
    const Lan::ChunkAddress near{DimensionId::Overworld, -2, 0}, far{DimensionId::Overworld, -2, 1};
    stream.enqueue(fragment(1));
    require(!stream.take() && !stream.queue({}), "work ran before bootstrap");
    stream.begin(1);
    stream.installed(near, 7);
    stream.requested(far);
    require(!stream.needsRequest(far), "duplicate recovery");
    stream.retain({DimensionId::Overworld, 0, 0, 2});
    require(stream.needsRequest(far) && stream.revision(near) == 7, "radius pruning");
    stream.requested(far);
    require(stream.acceptEntities(1, 99) && stream.acceptEntities(1, 99) &&
            !stream.acceptEntities(1, 98), "same-tick or stale entity batches");
    require(stream.queue({}) && stream.queue({}), "pending actions");
    stream.sent(1);
    stream.enqueue(fragment(2));
    stream.begin(2);
    stream.begin(1);
    stream.enqueue(fragment(1));
    auto first = stream.take();
    require(stream.epoch() == 2 && first && first->sequence == 2 && !stream.take(),
            "early bulk was discarded or old terrain survived travel");
    require(stream.needsRequest(near) && stream.needsRequest(far) &&
            !stream.acceptEntities(1, 100) && stream.acceptEntities(2, 1), "epoch leaked across travel");
    require(!stream.pending() && !stream.acknowledge(1) && stream.queue({}), "old actions survived travel");
    InventoryWindowView window;
    window.id = 4;
    window.revision = 8;
    auto next = stream.nextAction(window);
    require(next && next->sequence == 3 && next->epoch == 2 && next->window == 4 &&
            next->inventory.revision == 8, "travel reset the connection sequence or used stale inventory");
    stream.sent(3);
    require(!stream.acknowledge(1) && !stream.nextAction(window) && stream.acknowledge(3) &&
            !stream.pending(), "stale acknowledgement consumed a new action");
    stream.enqueue(fragment(3));
    require(!stream.take(), "future terrain ran early");
    stream.reset();
    stream.begin(1);
    require(!stream.take() && stream.queue({}) && stream.nextAction(window)->sequence == 1,
            "reconnect retained a previous connection");
}

void bounds() {
    ReplicaStream stream;
    stream.begin(1);
    for (int i = 0; i < 32; ++i) require(stream.queue({}), "early action rejection");
    require(!stream.queue({}), "unbounded action queue");
    for (size_t i = 0; i < Lan::MAX_MESSAGES_PER_POLL; ++i) stream.enqueue(fragment(1));
    bool rejected = false;
    try { stream.enqueue(fragment(1)); } catch (const Lan::ProtocolError&) { rejected = true; }
    require(rejected, "unbounded terrain queue");
    stream.begin(2);
    stream.enqueue(fragment(2));
    require(stream.take().has_value(), "terrain queue stayed full after travel");
}
}

int main() {
    try {
        travel();
        bounds();
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
