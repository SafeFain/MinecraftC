#include "world/WorldReplication.h"
#include "world/Chunk.h"
#include <set>
#include "world/ChunkCoordinates.h"
#include <algorithm>

bool WorldReplication::installReplicaSnapshot(int cx, int cz, const std::vector<uint16_t>& blocks) {
    if (!m_enabled || blocks.size() != Config::CHUNK_VOLUME) return false;
    for (auto id : blocks)
        if (!isValidBlockId(static_cast<BlockId>(id), m_chunks.content())) return false;
    Chunk* chunk = m_chunks.find(cx, cz);
    if (!chunk || chunk->lifecycle.load() == Chunk::LifecycleState::Warm) return false;
    std::vector<glm::ivec3> changed;
    const bool existing = chunk->generated.load();
    if (existing) {
        m_lighting.rebuild();
        std::vector<uint16_t> previous;
        chunk->copyRawBlocks(previous);
        for (size_t i = 0; i < blocks.size(); ++i) {
            if (previous[i] == blocks[i]) continue;
            const int x = static_cast<int>(i % 16), z = static_cast<int>((i / 16) % 16);
            const int y = static_cast<int>(i / 256) + Config::WORLD_MIN_Y;
            changed.push_back({cx * 16 + x, y, cz * 16 + z});
        }
    }
    chunk->loadRawBlocks(blocks);
    chunk->generated = true;
    chunk->cacheChecked = true;
    chunk->lifecycle = Chunk::LifecycleState::WaitingForMesh;
    if (!existing) {
        chunk->lightingInitialized = false;
        m_lighting.markDirty();
    } else m_lighting.updateLightingBatch(changed);
    for (const auto& offset : ChunkCoordinates::NEIGHBOR_DEPENDENCY_OFFSETS) {
        if (auto* neighbor = m_chunks.find(cx + offset[0], cz + offset[1])) neighbor->markDirty();
    }
    return true;
}

bool WorldReplication::installReplicaEdits(int cx, int cz, const std::vector<std::pair<uint32_t, BlockId>>& edits) {
    if (!m_enabled || edits.empty() || edits.size() > 4096) return false;
    Chunk* chunk = m_chunks.find(cx, cz);
    if (!chunk || !chunk->generated.load() || chunk->lifecycle.load() == Chunk::LifecycleState::Warm) return false;
    std::set<uint32_t> indices;
    for (const auto& edit : edits)
        if (edit.first >= Config::CHUNK_VOLUME || !isValidBlockId(edit.second, m_chunks.content()) ||
            !indices.insert(edit.first).second) return false;
    m_lighting.rebuild();
    std::vector<glm::ivec3> changed;
    std::vector<BlockEdit> writes;
    writes.reserve(edits.size());
    for (const auto& edit : edits) {
        const int x = static_cast<int>(edit.first % 16), z = static_cast<int>((edit.first / 16) % 16);
        const int y = static_cast<int>(edit.first / 256) + Config::WORLD_MIN_Y;
        writes.push_back({{x,y,z},edit.second});
        changed.push_back({cx * 16 + x, y, cz * 16 + z});
    }
    chunk->installBlockBatch(BlockEditMode::Restore,writes);
    for(const auto& offset:ChunkCoordinates::NEIGHBOR_DEPENDENCY_OFFSETS)
        if(auto* neighbor=m_chunks.find(cx+offset[0],cz+offset[1]))neighbor->markDirty();
    m_lighting.updateLightingBatch(changed);
    return true;
}

// The protocol adapter has already checked the epoch and dimension. Validate
// the entire group before reserving companions outside the normal radius.
bool WorldReplication::installReplicaBatch(uint64_t tick, std::span<const ReplicaColumn> columns,
                                      std::vector<Redstone::PistonMotion> motions) {
    if (!m_enabled || tick < m_tick) return false;
    std::set<std::pair<int, int>> addresses;
    std::set<uint64_t> ids;
    std::set<Redstone::Position> reserved;
    for (const auto& motion : motions) {
        if (!Redstone::validMotion(motion) || !ids.insert(motion.id).second) return false;
        for (const auto& move : motion.moves)
            if (!isValidBlockId(static_cast<BlockId>(move.block), m_chunks.content())) return false;
        for (const auto& edit : motion.edits())
            if (!reserved.insert(edit.first).second) return false;
    }
    for (const auto& column : columns) {
        if (column.blocks.size() != Config::CHUNK_VOLUME ||
            !addresses.emplace(column.x, column.z).second) return false;
        for (auto id : column.blocks)
            if (!isValidBlockId(static_cast<BlockId>(id), m_chunks.content())) return false;
    }

    for (const auto& column : columns) {
        auto* target = m_chunks.get(column.x, column.z);
        if (target->lifecycle == Chunk::LifecycleState::Warm)
            target->lifecycle = Chunk::LifecycleState::Requested;
    }
    for (const auto& column : columns) {
        if (!installReplicaSnapshot(column.x, column.z, column.blocks))
            throw std::logic_error("Validated replica column lost residency");
    }
    m_tick = tick;
    m_motions = std::move(motions);
    for (auto [x,z] : addresses) m_invalidate(x,z);
    return true;
}
