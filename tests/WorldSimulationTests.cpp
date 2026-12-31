#include "world/World.h"

#include <memory>
#include <type_traits>
#include <utility>

template<class T>
concept CanChangeLifecycle = requires(T& view) {
    view.getActiveChunks().front()->lifecycle = Chunk::LifecycleState::Requested;
};
static_assert(!CanChangeLifecycle<IWorldScene>);
static_assert(std::is_same_v<decltype(std::declval<World&>().getSimulationChunks()),
                             std::span<const Chunk* const>>);

int main() {
    auto world = std::make_unique<World>(ContentContext{}, 42, WorldType::Superflat);
    if (world->terrainSeed() != 42) return 4;
    world->generateChunk(-1, 0);
    if (!world->isGeneratedAt(-1, 8) || world->getSimulationChunks().size() != 1) return 1;
    world->setBlock(-1, 240, 8, BlockId::STONE);
    world->tickInteractiveBlocks([](const auto&) { return false; });
    if (world->getBlock(-1, 240, 8) != BlockId::STONE ||
        world->getSkyLight(-1, 240, 8) != 0) return 2;
    if (!world->unloadChunk(-1, 0) || world->getLoadedBlock(-1, 240, 8) ||
        !world->getSimulationChunks().empty()) return 3;
}
