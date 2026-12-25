#pragma once
#include <atomic>
#include <chrono>
#include <cstdint>
#include <mutex>
#include <vector>
#include <utility>

namespace Perf {
using Tick = uint64_t;
inline Tick now() {
    return std::chrono::duration_cast<std::chrono::nanoseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count();
}
inline unsigned thread() {
    static std::atomic<unsigned> next{1};
    thread_local const unsigned id = next++;
    return id;
}
struct Event {
    const char* name;
    Tick start, end, link;
    unsigned tid;
};
inline std::atomic<unsigned> level{1};
inline std::atomic<Tick> epoch{1}, serial{1}, dropped{0};
inline std::mutex guard;
inline std::vector<Event> events;
inline void record(Tick generation, Event e) {
    if (!generation || generation != epoch.load() || level != 3) return;
    std::unique_lock lock(guard,std::try_to_lock);
    if (!lock || events.size() >= 262144) { ++dropped; return; }
    if (generation == epoch.load()) events.push_back(e);
}
inline void reset() {
    std::lock_guard lock(guard);
    ++epoch;
    events.clear();
    dropped=0;
}
struct Scope {
    const char* name;
    Tick generation = level==3 ? epoch.load() : 0;
    Tick start = generation ? now() : 0;
    ~Scope() {
        if (generation) record(generation,{name,start,now(),0,thread()});
    }
};
template<class F> auto queued(F task) {
    if (level!=3) return task;
    const Tick generation=epoch.load(), id=serial++, stamp=now();
    record(generation,{"enqueue",stamp,stamp,id,thread()});
    return F([work=std::move(task),generation,id]() mutable {
        const auto start=now();
        record(generation,{"dispatch",start,start,id,thread()});
        Scope scope{"worker"};
        work();
    });
}
}
