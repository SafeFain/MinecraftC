#pragma once

#include "entity/EntityManager.h"
#include "game/Weather.h"
#include "world/LodSettings.h"
#include <filesystem>
#include "renderer/RenderEnvironment.h"
#include <memory>

class EntityPresenter;
class SaveStore;
class WorldRuntime;

// Each dimension retains its terrain, entity IDs, weather and tick clocks while
// players travel. Store declaration order keeps streaming I/O dependencies alive.
struct DimensionSimulation {
    DimensionSimulation();
    ~DimensionSimulation();
    std::unique_ptr<SaveStore> store;
private:
    std::unique_ptr<WorldRuntime> ownedWorld;
public:
    WorldRuntime& world;
    // Declared before entities so all entity presentation pointers are dead
    // before the presenter that owns their animation state.
    std::unique_ptr<EntityPresenter> presenter;
    EntityManager entities;
    DayNightCycle daylight;
    WeatherSystem weather;
    uint64_t ticks = 0;
    bool initialized = false;
};
