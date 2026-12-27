#pragma once

#include <span>

struct DimensionSimulation;
struct EntityPlayerView;

// Tick reactions precede fluid work, while TNT waits until after weather.
// A checkpoint drains both queues after resolving deferred block edits.
namespace WorldEffectProcessor {
void reactions(DimensionSimulation& runtime, std::span<const EntityPlayerView> players);
void ignitions(DimensionSimulation& runtime);
void drainForSave(DimensionSimulation& runtime, std::span<const EntityPlayerView> players);
}
