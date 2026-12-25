#pragma once
#include "debug/PerformanceTrace.h"
#include <array>

namespace Perf {
// Main-thread simulation slices may resume several times within a frame.
enum Stage { Streaming, Entities, Weather, BlockEntities, Redstone, Reactions, Fluids, Random, Environment, StageCount };
inline thread_local std::array<double,StageCount> stageMs{};
struct Phase {
    Stage stage;
    Scope trace;
    Tick start=level>=2?now():0;
    ~Phase() {
        if(start) stageMs[stage]+=double(now()-start)/1e6;
    }
};
}
