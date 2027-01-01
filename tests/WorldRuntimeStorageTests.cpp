#include "TestSupport.h"
#include "game/SaveStore.h"
#include "threading/ThreadPool.h"
#include "world/WorldContent.h"
#include "world/WorldRuntime.h"

#include <chrono>
#include <stdexcept>

namespace {
WorldContentSnapshot palette(uint16_t number, bool luminous) {
    WorldContent data;
    data.requirements.emplace_back("example", "1");
    auto& block = data.blocks[number];
    block.key = luminous ? "example:lamp" : "example:rock";
    block.name = luminous ? "Lamp" : "Rock";
    block.properties.solid = true;
    BlockCollisionBoxes geometry{};
    geometry.count = 1;
    geometry.boxes[0] = {{0,0,0}, {1,luminous ? 1.f : .5f,1}};
    block.selection = block.collision = block.model = geometry;
    block.materials.fill(luminous ? "dirt" : "stone");
    block.emission = luminous ? 13 : 0;
    auto& item = data.items[number];
    item.key = luminous ? "example:glow" : "example:dust";
    item.properties.maxStack = luminous ? 8 : 32;
    return freezeWorldContent(std::move(data));
}

void openPair(const std::filesystem::path& root, ThreadPool& pool, bool writing) {
    const uint16_t lamp = writing ? 4096 : 4111;
    const uint16_t rock = writing ? 4096 : 4122;
    const auto lights = palette(lamp, true);
    const auto rocks = palette(rock, false);
    if (getFaceTextureIndex(static_cast<BlockId>(lamp), FaceDir::TOP, *lights) !=
            getAtlasTextureIndex(BlockTexture::Dirt) ||
        getFaceTextureIndex(static_cast<BlockId>(rock), FaceDir::TOP, *rocks) !=
            getAtlasTextureIndex(BlockTexture::Stone))
        throw std::runtime_error("Plugin material leaked across registries");
    SaveStore a(root / "a", lights), b(root / "b", rocks);
    WorldRuntime first(lights), second(rocks);
    auto start = [&](WorldRuntime& world, SaveStore& files) {
        world.setThreadPool(&pool);
        world.setSaveStore(&files);
        world.resetForNewSeed(123, WorldType::Superflat);
        world.streaming.update({-8.5, 70.0, 20.5}, 1);
        world.streaming.enqueueGeneration();
    };
    first.streaming.setRenderDistance(0);
    second.streaming.setRenderDistance(1);
    start(first, a);
    start(second, b);
    if (first.streaming.generationProgress().total != 1 ||
        second.streaming.generationProgress().total != 5)
        throw std::runtime_error("World streaming windows are not isolated");
    const auto timeout = std::chrono::steady_clock::now() + std::chrono::seconds(30);
    while (!first.isGeneratedAt(-8, 20) || !second.isGeneratedAt(-8, 20)) {
        for (auto* world : {&second, &first}) {
            world->streaming.enqueueGeneration();
            world->streaming.waitForInitialGeneration(5);
            world->streaming.processCompletedGenerations();
        }
        if (std::chrono::steady_clock::now() > timeout) throw std::runtime_error("Pair loading timed out");
    }
    if (writing) {
        first.setBlock(-8, 210, 20, static_cast<BlockId>(lamp));
        second.setBlock(-8, 210, 20, static_cast<BlockId>(rock));
        first.saves.beginModifiedChunkAutosave();
        second.saves.beginModifiedChunkAutosave();
        if (!second.saves.flushModifiedChunks() || !first.saves.flushModifiedChunks())
            throw std::runtime_error("Pair flush did not complete");
    }
    const auto hits = [](const WorldRuntime& world, double y) {
        auto hit = world.raycast({-7.5, y, 22.5}, {0, 0, -1}, 3);
        return hit && hit->blockPos == glm::ivec3(-8, 210, 20);
    };
    if (hits(second, 210.75) || !hits(first, 210.75) ||
        !hits(first, 210.25) || !hits(second, 210.25) ||
        second.supportsFace({-8,210,20}, FaceDir::TOP) ||
        !first.supportsFace({-8,210,20}, FaceDir::TOP))
        throw std::runtime_error("Storage round trip changed world-specific geometry");
    if (first.getBlock(-8, 210, 20) != static_cast<BlockId>(lamp) ||
        second.getBlock(-8, 210, 20) != static_cast<BlockId>(rock) ||
        first.getBlockLight(-8, 210, 20) != 13 || second.getBlockLight(-8, 210, 20) != 0 ||
        getItemProps(static_cast<ItemId>(lamp), first.registry()).maxStack != 8 ||
        getItemProps(static_cast<ItemId>(rock), second.registry()).maxStack != 32)
        throw std::runtime_error(std::string(writing ? "Before close" : "After reopen") +
            " blocks " + std::to_string(unsigned(first.getBlock(-8, 210, 20))) + "/" +
            std::to_string(unsigned(second.getBlock(-8, 210, 20))) + " light " +
            std::to_string(first.getBlockLight(-8, 210, 20)) + "/" +
            std::to_string(second.getBlockLight(-8, 210, 20)) + " stacks " +
            std::to_string(getItemProps(static_cast<ItemId>(lamp), first.registry()).maxStack) + "/" +
            std::to_string(getItemProps(static_cast<ItemId>(rock), second.registry()).maxStack));
}
}

int main() try {
    TestSupport::TemporaryDirectory root;
    ThreadPool pool(2);
    openPair(root.path(), pool, true);
    openPair(root.path(), pool, false);
    return 0;
} catch (...) { return TestSupport::reportUnhandledException("world_runtime_storage"); }
