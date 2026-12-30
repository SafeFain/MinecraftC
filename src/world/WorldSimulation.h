#pragma once

#include <cstdint>
#include <glm/glm.hpp>
#include <unordered_map>
#include <vector>

#include "game/Weather.h"
#include "world/Block.h"

class ThreadPool;
class ChunkStore;
class WorldBlocks;
class WorldPersistence;

// Owns the deterministic survival/world simulation ticks: crop and sapling
// growth over player edits, precipitation-driven snow accumulation and melt,
// fire spread and aging, and TNT ignition reporting from fire spread. Block
// access goes through
// the owning WorldBlocks; override iteration uses the persistence component.
class WorldSimulation {
    friend struct BlockBehaviorRegistry;
public:
    WorldSimulation(WorldBlocks& world, WorldPersistence& persistence,
                    ChunkStore& chunks)
        : m_world(world), m_persistence(persistence), m_chunks(chunks) {}

    void setThreadPool(ThreadPool* pool) { m_threadPool = pool; }
    void tickSurvival(const glm::dvec3& playerPosition, uint64_t tick,
                      bool raining = false);
    void tickSurvival(const std::vector<glm::dvec3>& playerPositions, uint64_t tick,
                      bool raining = false);
    bool stepRandomTicks(const std::vector<glm::dvec3>& players,uint64_t tick,bool raining,size_t budget);
    uint64_t randomDraws() const { return m_draws; }
    void tickWeather(const WeatherSystem& weather, bool daytime, uint64_t tick);

    // Drain the TNT ignition list accumulated since the last call.
    std::vector<glm::ivec3> takeTntIgnitions();

    // Drop simulation state (seed reset / teardown).
    void clear() {
        m_playerPositions.clear();
        m_fireAges.clear();
        m_sections.clear(); m_section=0; m_draw=0; m_draws=0;
        m_tntIgnitions.clear();
    }

private:
    struct BlockPosHash {
        size_t operator()(const glm::ivec3& p) const {
            size_t h = std::hash<int>{}(p.x);
            h ^= std::hash<int>{}(p.y) + 0x9e3779b9u + (h << 6) + (h >> 2);
            h ^= std::hash<int>{}(p.z) + 0x9e3779b9u + (h << 6) + (h >> 2);
            return h;
        }
    };

    bool growSapling(const glm::ivec3& p, BlockId sapling);
    bool hasWaterForFarmland(const glm::ivec3& position, bool raining) const;

    std::vector<glm::ivec3> m_sections;
    size_t m_section=0;
    uint32_t m_draw=0, m_speed=0;
    uint64_t m_draws=0;
    std::vector<glm::dvec3> m_playerPositions;
    ThreadPool* m_threadPool = nullptr;
    WorldBlocks& m_world;
    WorldPersistence& m_persistence;
    ChunkStore& m_chunks;
    std::unordered_map<glm::ivec3, uint8_t, BlockPosHash> m_fireAges;
    std::vector<glm::ivec3> m_tntIgnitions;
};
