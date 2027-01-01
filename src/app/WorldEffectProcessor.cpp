#include "app/WorldEffectProcessor.h"
#include "world/WorldRuntime.h"

#include "app/DimensionSimulation.h"
#include "player/Player.h"

namespace WorldEffectProcessor {
void reactions(DimensionSimulation& runtime, std::span<const EntityPlayerView> players) {
    for (const auto& sweep : runtime.world.effects.takePistonSweeps()) {
        runtime.entities.pushPiston(sweep);
        for (const auto& view : players) view.player->pushPiston(sweep);
    }
    for (const auto& [position, stack] : runtime.world.effects.takeSupportDrops())
        runtime.entities.spawnItem(glm::dvec3(position) + glm::dvec3(.5), stack);
}

void ignitions(DimensionSimulation& runtime) {
    for (const auto& position : runtime.world.effects.takeTntIgnitions())
        runtime.entities.primeTnt(position, 4, false);
}

void drainForSave(DimensionSimulation& runtime, std::span<const EntityPlayerView> players) {
    runtime.world.edits.flushDeferredBlockEdits();
    reactions(runtime, players);
    ignitions(runtime);
}
}
