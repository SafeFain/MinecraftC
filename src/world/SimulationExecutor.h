#pragma once

#include <cstdint>
#include <functional>
#include <future>
#include <vector>

struct SimulationExecutor {
    using Draws = std::vector<uint64_t>;
    using Read = std::function<void(size_t)>;
    std::function<void(size_t, size_t, const Read&)> parallel;
    std::function<size_t()> available;
    std::function<std::future<Draws>(std::function<Draws()>)> submit;

    void run(size_t count, size_t grain, const Read& read) const {
        if (parallel) parallel(count, grain, read);
        else for (size_t i = 0; i < count; ++i) read(i);
    }
};
