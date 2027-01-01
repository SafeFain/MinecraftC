#pragma once

#include <cstddef>

// Streaming and generation progress counters.
struct StreamingProgress {
    std::size_t completed = 0;
    std::size_t total = 0;
    std::size_t cacheHits = 0;
    std::size_t cacheMisses = 0;
    std::size_t lightingReady = 0;
    std::size_t meshReady = 0;
    std::size_t renderable = 0;
};
