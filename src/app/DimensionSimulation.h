#pragma once

#include "entity/EntityManager.h"
#include "game/Weather.h"
#include "world/World.h"
#include "renderer/RenderEnvironment.h"
#include <memory>

class EntityPresenter;
class SaveStore;

// Each dimension retains its terrain, entity IDs, weather and tick clocks while
// players travel. Store declaration order keeps streaming I/O dependencies alive.
struct DimensionSimulation {
    DimensionSimulation();
    ~DimensionSimulation();
    std::unique_ptr<SaveStore> store;
    World world;
    // Declared before entities so all entity presentation pointers are dead
    // before the presenter that owns their animation state.
    std::unique_ptr<EntityPresenter> presenter;
    EntityManager entities{world};
    DayNightCycle daylight;
    WeatherSystem weather;
    uint64_t ticks = 0;
    enum class Phase { Idle, Weather, BlockEntities, Interactive, Reactions, Fluid, Random, Environment, Complete };
    Phase phase = Phase::Idle;
    size_t fluidExamined=0;
    std::vector<glm::dvec3> tickPositions;
    bool initialized = false;
};
