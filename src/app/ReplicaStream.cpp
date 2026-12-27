#include "app/ReplicaStream.h"

#include <algorithm>
#include <cmath>
#include <utility>

bool ReplicaStream::Range::contains(const Lan::ChunkAddress& address) const {
    const int64_t dx = int64_t{address.x} - x, dz = int64_t{address.z} - z;
    return address.dimension == dimension && std::abs(dx) <= radius && std::abs(dz) <= radius &&
           dx * dx + dz * dz <= int64_t{radius} * radius;
}

void ReplicaStream::reset() {
    *this = ReplicaStream{};
}

void ReplicaStream::begin(uint64_t epoch) {
    if (epoch <= current) return;
    current = epoch;
    entityTick = 0;
    revisions.clear();
    recovery.clear();
    subscriptions.clear();
    assembler.clear();
    actions.clear();
    inFlight = 0;
    // Bulk TCP order is preserved even when control skips multiple epochs.
    while (!terrain.empty() && terrain.front().epoch < current) {
        bytes -= terrain.front().message.payload.size();
        terrain.pop_front();
    }
}

bool ReplicaStream::acceptEntities(uint64_t epoch, uint64_t tick) {
    if (epoch != current || tick < entityTick) return false;
    entityTick = tick;
    return true;
}

void ReplicaStream::enqueue(Lan::Message message) {
    // Read only the stream prefix here. Full terrain decoding stays within
    // the per-poll work limit, even when a burst arrives before player state.
    Lan::Reader reader(message.payload);
    if (message.type == Lan::MessageType::BlockTransaction) {
        if (reader.u8() != 2) throw Lan::ProtocolError("Unknown transaction fragment schema");
    } else {
        if (message.type != Lan::MessageType::ChunkSnapshot && message.type != Lan::MessageType::ChunkDelta &&
            message.type != Lan::MessageType::LodColumns) throw Lan::ProtocolError("Unexpected host bulk message");
        if (reader.u8() != 1) throw Lan::ProtocolError("Unknown terrain schema");
        (void)Lan::readDimension(reader);
    }
    const auto epoch = reader.u64();
    if (!epoch) throw Lan::ProtocolError("Invalid terrain epoch");
    if (epoch < current || (!terrain.empty() && epoch < terrain.back().epoch)) return;
    if (message.payload.size() > Lan::MAX_QUEUED_BYTES - bytes || terrain.size() >= Lan::MAX_MESSAGES_PER_POLL)
        throw Lan::ProtocolError("Replica terrain queue is full");
    terrain.push_back({epoch, std::move(message)});
    bytes += terrain.back().message.payload.size();
}

std::optional<Lan::Message> ReplicaStream::take() {
    if (terrain.empty() || terrain.front().epoch != current) return {};
    auto message = std::move(terrain.front().message);
    bytes -= message.payload.size();
    terrain.pop_front();
    return message;
}

std::optional<Lan::BlockTransaction> ReplicaStream::assemble(const Lan::Bytes& fragment) {
    auto transaction = assembler.push(fragment);
    if (transaction) {
        for (const auto& chunk : transaction->chunks)
            if (revision(chunk.address) > chunk.revision) return {};
    }
    return transaction;
}

uint64_t ReplicaStream::revision(const Lan::ChunkAddress& address) const {
    const auto it = revisions.find(address);
    return it == revisions.end() ? 0 : it->second;
}

void ReplicaStream::installed(const Lan::ChunkAddress& address, uint64_t number) {
    revisions[address] = number;
    recovery.erase(address);
}

void ReplicaStream::invalidate(const Lan::ChunkAddress& address) {
    revisions.erase(address);
    recovery.erase(address);
}

void ReplicaStream::retain(const Range& range) {
    std::erase_if(revisions, [&](const auto& entry) { return !range.contains(entry.first); });
    std::erase_if(recovery, [&](const auto& address) { return !range.contains(address); });
}

bool ReplicaStream::needsRequest(const Lan::ChunkAddress& address) const {
    return !revisions.contains(address) && !recovery.contains(address);
}

void ReplicaStream::requested(const Lan::ChunkAddress& address) {
    recovery.insert(address);
}

bool ReplicaStream::queue(Lan::GameAction action) {
    if (!current || actions.size() >= 32) return false;
    action.epoch = current;
    action.sequence = ++sequence;
    actions.push_back(std::move(action));
    return true;
}

std::optional<Lan::GameAction> ReplicaStream::nextAction(const InventoryWindowView& window) const {
    if (inFlight || actions.empty()) return {};
    auto action = actions.front();
    action.window = window.id;
    action.inventory.revision = window.revision;
    if (action.kind != Lan::ActionKind::Trade) action.inventory.containerRevision = window.containerRevision;
    return action;
}

void ReplicaStream::sent(uint64_t number) {
    if (!actions.empty() && actions.front().sequence == number) inFlight = number;
}

bool ReplicaStream::acknowledge(uint64_t number) {
    if (!inFlight || number < inFlight) return false;
    actions.pop_front();
    inFlight = 0;
    return true;
}
