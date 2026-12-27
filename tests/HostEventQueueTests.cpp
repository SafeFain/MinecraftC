#include "app/HostEventQueue.h"

#include <iostream>
#include <stdexcept>
#include <utility>

namespace {
void require(bool ok, const char* message) {
    if (!ok) throw std::runtime_error(message);
}

bool connected(uint64_t id) { return id == 1 || id == 2; }
bool admitted(uint64_t id) { return id == 1; }

Lan::Received input(uint64_t id, uint64_t sequence, size_t bytes = 0) {
    return {id, false, {Lan::MessageType::Input, sequence, Lan::Bytes(bytes)}};
}

void lifecycle() {
    HostEventQueue queue;
    auto batch = queue.collect({{2}, {}, {input(2, 1)}}, true, connected, admitted);
    require(!batch.ready && !queue.empty(), "suspended tick exposed a new guest");
    batch = queue.collect({{2}, {2}, {input(2, 2)}}, true, admitted, admitted);
    require(!batch.ready && queue.empty(), "departed guest left a join or input behind");
    batch = queue.collect({}, false, connected, admitted);
    require(batch.ready && batch.ready->joined.empty() && batch.ready->left.empty() &&
            batch.ready->messages.empty(), "idle publication needs an empty batch");

    batch = queue.collect({{2}, {}, {input(1, 1), input(2, 1)}}, true, connected, admitted);
    require(!batch.ready, "tick exposed deferred messages");
    batch = queue.collect({{}, {1}, {}}, false, [](uint64_t id) { return id == 2; }, admitted);
    require(batch.ready && batch.ready->left == std::vector<uint64_t>{1} &&
            batch.ready->joined == std::vector<uint64_t>{2} && batch.ready->messages.size() == 1 &&
            batch.ready->messages.front().peer == 2 && queue.empty(), "departure removed another peer's input");
}

void ordering() {
    for (bool defer : {false, true}) {
        HostEventQueue queue;
        Lan::SessionEvents first{{}, {}, {input(2, 1), input(1, 2)}};
        Lan::SessionEvents last{{}, {}, {input(1, 1), input(1, 2)}};
        last.messages.back().chunks = true;
        if (defer) {
            require(!queue.collect(std::move(first), true, connected, admitted).ready, "early dispatch");
        } else {
            last.messages.insert(last.messages.begin(), first.messages.begin(), first.messages.end());
        }
        const auto batch = queue.collect(std::move(last), false, connected, admitted);
        require(batch.ready && batch.ready->messages.size() == 4 && queue.empty(), "incomplete batch");
        const auto& messages = batch.ready->messages;
        require(messages[0].peer == 1 && messages[0].message.sequence == 1 &&
                messages[1].peer == 1 && messages[1].message.sequence == 2 && !messages[1].chunks &&
                messages[2].peer == 1 && messages[2].message.sequence == 2 && messages[2].chunks &&
                messages[3].peer == 2, "unstable peer and sequence order");
    }
}

Lan::SessionEvents fullQueue(uint64_t peer) {
    Lan::SessionEvents events;
    for (size_t i = 0; i < Lan::MAX_QUEUED_BYTES / Lan::MAX_PAYLOAD; ++i)
        events.messages.push_back(input(peer, i + 1, Lan::MAX_PAYLOAD - sizeof(Lan::Received)));
    return events;
}

void limits() {
    HostEventQueue queue;
    auto batch = queue.collect(fullQueue(1), true, connected, admitted);
    require(!batch.ready && batch.overflow.empty(), "exact byte limit rejected");
    batch = queue.collect({{2}, {}, {input(1, 5), input(2, 1), input(1, 6)}}, false, connected, admitted);
    require(batch.overflow == std::vector<uint64_t>{1} && batch.ready &&
            batch.ready->left == std::vector<uint64_t>{1} && batch.ready->messages.size() == 1 &&
            batch.ready->messages.front().peer == 2, "overflow during drain replayed inputs or affected another peer");

    auto joining = fullQueue(2);
    joining.joined.push_back(2);
    joining.messages.push_back(input(2, 5));
    batch = queue.collect(std::move(joining), true, connected, admitted);
    require(!batch.ready && batch.overflow == std::vector<uint64_t>{2} && queue.empty(),
            "overflow retained a pending admission");

    batch = queue.collect(fullQueue(1), true, connected, admitted);
    require(batch.overflow.empty(), "old bytes survived a departure");
    batch = queue.collect({{}, {}, {input(1, 5)}}, true, connected, admitted);
    require(!batch.ready && !queue.empty() && batch.overflow == std::vector<uint64_t>{1},
            "overflow must disconnect immediately and defer actor removal");
    batch = queue.collect({{}, {1}, {}}, false, [](uint64_t) { return false; }, admitted);
    require(batch.ready && batch.ready->left == std::vector<uint64_t>{1}, "duplicate departure");

    for (int i = 0; i < 3; ++i) {
        batch = queue.collect(fullQueue(1), true, connected, admitted);
        require(batch.overflow.empty(), "stale byte accounting after drain or room close");
        if (i == 0) queue.clear();
        batch = queue.collect({}, false, connected, admitted);
        require(batch.ready && batch.ready->messages.size() == (i == 0 ? 0 : Lan::MAX_QUEUED_BYTES / Lan::MAX_PAYLOAD),
                "room close or normal drain lost track of queued messages");
    }
}
}

int main() {
    try {
        lifecycle();
        ordering();
        limits();
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
