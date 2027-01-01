#pragma once

#include "world/ChunkStore.h"
#include "world/PistonMotion.h"
#include "world/WorldLighting.h"

#include <functional>
#include <span>

class WorldReplication {
public:
    WorldReplication(const WorldReplication&) = delete;
    WorldReplication& operator=(const WorldReplication&) = delete;
    WorldReplication(ChunkStore& chunks, WorldLighting& lighting, const bool& enabled,
                     std::function<void(std::vector<Redstone::PistonMotion>)> install,
                     std::function<void(int, int)> invalidate)
        : m_chunks(chunks), m_lighting(lighting), m_enabled(enabled),
          m_install(std::move(install)), m_invalidate(std::move(invalidate)) {}

    struct ReplicaColumn {
        int x, z;
        const std::vector<uint16_t>& blocks;
    };
    bool installReplicaBatch(uint64_t tick, std::span<const ReplicaColumn> columns,
                             std::vector<Redstone::PistonMotion> motions);
    bool installReplicaSnapshot(int cx, int cz, const std::vector<uint16_t>& blocks);
    bool installReplicaEdits(int cx, int cz, const std::vector<std::pair<uint32_t, BlockId>>& edits);

    void reset() { m_tick = 0; }

private:
    ChunkStore& m_chunks;
    WorldLighting& m_lighting;
    const bool& m_enabled;
    std::function<void(std::vector<Redstone::PistonMotion>)> m_install;
    std::function<void(int, int)> m_invalidate;
    uint64_t m_tick = 0;
};
