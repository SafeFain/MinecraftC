#include "app/HostEventQueue.h"

#include <algorithm>
#include <tuple>
#include <utility>

bool HostEventQueue::empty() const {
    return pending.joined.empty() && pending.left.empty() && pending.messages.empty();
}

void HostEventQueue::clear() {
    pending = {};
    queuedBytes.clear();
}

void HostEventQueue::depart(uint64_t peer, bool admitted) {
    std::erase(pending.joined, peer);
    std::erase_if(pending.messages, [peer](const auto& item) { return item.peer == peer; });
    queuedBytes.erase(peer);
    // A disconnect requested on overflow is also reported by the next transport poll.
    if (admitted && std::find(pending.left.begin(), pending.left.end(), peer) == pending.left.end())
        pending.left.push_back(peer);
}

HostEventQueue::Result HostEventQueue::collect(Lan::SessionEvents incoming, bool tickInProgress,
                                              const PeerCheck& connected, const PeerCheck& admitted) {
    Result result;
    if (tickInProgress || !empty()) {
        for (auto peer : incoming.left) depart(peer, admitted(peer));
        for (auto peer : incoming.joined)
            if (connected(peer)) pending.joined.push_back(peer);
        for (auto& item : incoming.messages) {
            const auto peer = item.peer;
            if (!connected(peer) ||
                std::find(result.overflow.begin(), result.overflow.end(), peer) != result.overflow.end())
                continue;
            auto& bytes = queuedBytes[peer];
            const auto cost = sizeof(item) + item.message.payload.size();
            if (cost > Lan::MAX_QUEUED_BYTES - bytes) {
                // This poll can be the drain itself. Never replay a disconnected peer's inputs.
                depart(peer, admitted(peer));
                result.overflow.push_back(peer);
                continue;
            }
            bytes += cost;
            pending.messages.push_back(std::move(item));
        }
        if (tickInProgress) return result;
        incoming = std::exchange(pending, {});
        queuedBytes.clear();
    }
    std::stable_sort(incoming.messages.begin(), incoming.messages.end(), [](const auto& a, const auto& b) {
        return std::tie(a.peer, a.message.sequence) < std::tie(b.peer, b.message.sequence);
    });
    result.ready = std::move(incoming);
    return result;
}
