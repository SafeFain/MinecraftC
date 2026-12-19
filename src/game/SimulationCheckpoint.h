#pragma once
#include <cstdint>
#include <filesystem>
#include <functional>
#include <vector>
#include <utility>

// During synchronous encoding, a partition can leave its dirty set before
// another partition fails. Requeue it only if the entire capture aborts.
// No callbacks or pointers into the world survive into the incremental writer.
namespace SimulationCheckpoint {
using ParallelEncoder=std::function<void(size_t,const std::function<void(size_t)>&)>;
class Encoding {
    static inline thread_local Encoding* current=nullptr;
    std::vector<std::function<void()>> retry;
public:
    Encoding() {current=this;}
    Encoding(const Encoding&)=delete;
    Encoding& operator=(const Encoding&)=delete;
    ~Encoding() {
        current=nullptr;
        for(auto& callback:retry)callback();
    }
    void commit() {retry.clear();}
    template<class F>
    static void onFailure(F&& callback) {
        if(current)current->retry.emplace_back(std::forward<F>(callback));
    }
};
}


// Encode at a committed tick boundary. Each call stages one immutable
// partition, then publishes the recovery manifest and returns true.
std::function<bool()> captureSimulationCheckpoint(const std::filesystem::path& root,
    uint64_t tick,const std::function<void()>& encode,
    const SimulationCheckpoint::ParallelEncoder& parallel={});
