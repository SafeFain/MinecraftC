#pragma once

#include "network/Session.h"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <vector>

class HostEventQueue {
public:
    using PeerCheck = std::function<bool(uint64_t)>;
    struct Result {
        // An empty batch still permits publication. No batch means the tick is suspended.
        std::optional<Lan::SessionEvents> ready;
        std::vector<uint64_t> overflow;
    };

    [[nodiscard]] Result collect(Lan::SessionEvents incoming, bool tickInProgress,
                                 const PeerCheck& connected, const PeerCheck& admitted);
    bool empty() const;
    void clear();

private:
    Lan::SessionEvents pending;
    std::map<uint64_t, size_t> queuedBytes;
    void depart(uint64_t peer, bool admitted);
};
