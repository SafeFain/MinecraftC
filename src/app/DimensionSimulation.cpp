#include "app/DimensionSimulation.h"
#include "world/WorldRuntime.h"

#include "entity/EntityPresenter.h"
#include "game/SaveStore.h"

DimensionSimulation::DimensionSimulation()
    : ownedWorld(std::make_unique<WorldRuntime>()), world(*ownedWorld), entities(world) {}
DimensionSimulation::~DimensionSimulation() = default;
