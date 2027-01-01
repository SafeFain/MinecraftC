#pragma once

#include "world/WorldRuntime.h"

// Only fixture setup can manufacture residency or inject transient block state.
struct WorldRuntimeFixture {
    static Chunk* chunk(WorldRuntime& runtime, int x, int z) {
        return runtime.m_core.getChunk(x, z);
    }
    static BlockEntity* entity(WorldRuntime& runtime, const glm::ivec3& position) {
        return runtime.m_core.getBlockEntity(position);
    }
    static uint64_t circuitDeviceSamples(const WorldRuntime& runtime) {
        return runtime.m_core.circuitDeviceSamples();
    }
    static uint64_t circuitConsumerVisits(const WorldRuntime& runtime) {
        return runtime.m_core.circuitConsumerVisits();
    }
    static WorldSimulation& simulation(WorldRuntime& runtime) {
        return runtime.m_core.simulation();
    }
};
