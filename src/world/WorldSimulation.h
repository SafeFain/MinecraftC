#pragma once

#include <span>

#include <cstdint>
#include <glm/glm.hpp>
#include <unordered_map>
#include <vector>

#include "game/Weather.h"
#include "game/GameRules.h"
#include "world/BlockEdit.h"
#include "world/WorldViews.h"
#include "game/GameRuleRegistry.h"

#include "world/SimulationExecutor.h"
class Chunk;

class ISimulationWorld : public virtual IBlockView {
public:
    virtual const Plugins::ContentState& registry() const = 0;
    virtual DimensionId dimension() const = 0;
    virtual uint64_t terrainSeed() const = 0;
    virtual const GameRuleSet& gameRules() const = 0;
    virtual std::span<const Chunk* const> getSimulationChunks() const = 0;
    virtual bool pistonReserved(const glm::ivec3&) const = 0;
    virtual uint8_t getSkyLight(int,int,int) const = 0;
    virtual uint8_t getBlockLight(int,int,int) const = 0;
    virtual bool hasSkyAccess(int,int,int) const = 0;
    virtual int getSurfaceY(int,int) const = 0;
    virtual PrecipitationType precipitationAt(int,int,int) const = 0;
    virtual void setBlock(int,int,int,BlockId) = 0;
    virtual void randomTickLava(glm::ivec3,uint64_t) = 0;
    virtual bool scheduleLeaf(glm::ivec3,BlockId) = 0;
    virtual bool commitGrowth(const std::vector<BlockEdit>&) = 0;
    virtual std::vector<glm::ivec3> activeFires(uint64_t,size_t) const = 0;
};

class WorldSimulation {
public:
    explicit WorldSimulation(ISimulationWorld& world) : m_world(world) {}
    void onRandomTick(glm::ivec3,BlockId,uint64_t,size_t&,bool raining = false);

    void setExecutor(const SimulationExecutor& executor) { m_executor = executor; }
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
    SimulationExecutor m_executor;
    ISimulationWorld& m_world;
    std::unordered_map<glm::ivec3, uint8_t, BlockPosHash> m_fireAges;
    std::vector<glm::ivec3> m_tntIgnitions;
};
