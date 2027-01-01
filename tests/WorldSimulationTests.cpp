#include "world/World.h"

#include "world/WorldContent.h"
#include <cstdio>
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

namespace {
std::unique_ptr<World> customWorld(float height) {
    WorldContent definitions;
    auto& block = definitions.blocks[Plugins::FIRST_CONTENT_ID];
    block.key = "test:shape";
    block.name = "Shape";
    block.properties.solid = true;
    auto& behavior = definitions.blockBehaviors[Plugins::FIRST_CONTENT_ID];
    behavior.fields = MC_BLOCK_TAGS;
    behavior.tags = height == 1 ? MC_TAG_SAND : MC_TAG_FERTILE;
    behavior.encouragement = height == 1 ? 10 : 0;
    behavior.flammability = height == 1 ? 75 : 0;
    auto& plant = definitions.blocks[Plugins::FIRST_CONTENT_ID+1];
    plant.key = "test:plant";
    plant.name = "Plant";
    plant.drop = height == 1 ? ItemId::APPLE : ItemId::BREAD;
    auto& substrate = definitions.blockBehaviors[Plugins::FIRST_CONTENT_ID+1];
    substrate.fields = MC_BLOCK_SUBSTRATE;
    substrate.substrate = height == 1 ? MC_TAG_SAND : MC_TAG_FERTILE;
    BlockCollisionBoxes shape{};
    shape.count = 1;
    shape.boxes[0] = {{0,0,0}, {1,height,1}};
    block.selection = block.collision = block.model = shape;
    auto result = std::make_unique<World>(freezeWorldContent(std::move(definitions)), 42, WorldType::Superflat);
    result->generateChunk(0, 0);
    result->setBlock(5,240,5, static_cast<BlockId>(Plugins::FIRST_CONTENT_ID));
    return result;
}

bool checkNestedCommit(World& world) {
    std::vector<BlockId> changes;
    std::vector<uint64_t> revisions;
    bool nested = false;
    world.setBlockMutationCallback([&](int, int, uint64_t revision, uint32_t, BlockId id, bool) {
        revisions.push_back(revision);
        changes.push_back(id);
        if (changes.size() != 1) return;
        // The second outer write must be visible before the first notification.
        if (world.getBlock(9,240,8) != BlockId::GLASS) return;
        auto inner = world.beginBlockEditBatch();
        inner.setBlock({9,240,8}, BlockId::DIRT);
        inner.setBlock({10,240,8}, BlockId::STONE);
        nested = inner.commit();
    });
    auto outer = world.beginBlockEditBatch();
    outer.setBlock({8,240,8}, BlockId::STONE);
    outer.setBlock({9,240,8}, BlockId::GLASS);
    const bool committed = outer.commit();
    world.setBlockMutationCallback({});
    return committed && nested && world.getBlock(9,240,8) == BlockId::DIRT &&
           world.getBlock(10,240,8) == BlockId::STONE &&
           changes == std::vector<BlockId>{BlockId::STONE, BlockId::GLASS, BlockId::DIRT, BlockId::STONE} &&
           revisions == std::vector<uint64_t>{revisions[0], revisions[0]+1, revisions[0]+2, revisions[0]+3};
}

bool checkMemoryWorld() {
    auto w = std::make_unique<World>(ContentContext{}, 42, WorldType::Superflat);
    const glm::ivec3 p{-8,240,8};
    w->generateChunk(-1,0);
    w->setBlock(p.x,p.y,p.z,BlockId::CHEST);
    auto* chest = w->getBlockEntity(p);
    if (!chest) return false;
    chest->chest[0] = {ItemId::APPLE,3,0};
    w->setBlock(-6,240,8,BlockId::STONE);
    ButtonState button;
    button.material = DoorMaterial::Iron;
    button.attachment = FaceDir::TOP;
    if (!w->placeButton({-6,241,8},button) || !w->activateButton({-6,241,8})) return false;
    w->tickInteractiveBlocks([](const auto&) { return false; });
    w->beginModifiedChunkAutosave();
    if (!w->flushModifiedChunks() || w->hasModifiedChunks() || w->hasPendingModifiedChunkSaves()) return false;
    for (int cycle=0; cycle<2; ++cycle) {
        if (!w->unloadChunk(-1,0) || std::as_const(*w).getBlockEntity(p)) return false;
        w->generateChunk(-1,0);
        const auto* restored = std::as_const(*w).getBlockEntity(p);
        if (w->getLoadedBlock(p.x,p.y,p.z) != BlockId::CHEST || !restored ||
            restored->chest[0].id != ItemId::APPLE || restored->chest[0].count != 3) return false;
    }
    if (!decodeButton(w->getBlock(-6,241,8),button) || !button.pressed) return false;
    for (int tick=0; tick<32; ++tick) w->tickInteractiveBlocks([](const auto&) { return false; });
    return decodeButton(w->getBlock(-6,241,8),button) && !button.pressed;
}

bool checkStructureEntities() {
    // Native v23 TravelerHut, including negative world coordinates.
    auto w = std::make_unique<World>(ContentContext{}, 42, WorldType::Normal);
    const glm::ivec3 p{-143,98,31};
    w->generateChunk(-9,1);
    auto* chest = w->getBlockEntity(p);
    if (w->getLoadedBlock(p.x,p.y,p.z) != BlockId::CHEST || !chest ||
        !chest->lootInitialized || chest->type != BlockEntityType::Chest) return false;
    chest->chest = {};
    if (!w->unloadChunk(-9,1)) return false;
    w->generateChunk(-9,1);
    const auto* empty = std::as_const(*w).getBlockEntity(p);
    if (!empty || !empty->lootInitialized) return false;
    for (const auto& item : empty->chest) if (!item.empty()) return false;
    w->setBlock(p.x,p.y,p.z,BlockId::AIR);
    if (!w->unloadChunk(-9,1)) return false;
    w->generateChunk(-9,1);
    return !std::as_const(*w).getBlockEntity(p) && w->getLoadedBlock(p.x,p.y,p.z) == BlockId::AIR;
}

bool checkDrops(World& world, ItemId expected) {
    world.setBlock(4,240,5,static_cast<BlockId>(Plugins::FIRST_CONTENT_ID));
    world.setBlock(4,241,5,static_cast<BlockId>(Plugins::FIRST_CONTENT_ID+1));
    if (world.getBlock(4,241,5) == BlockId::AIR) return false;
    world.setBlock(4,240,5,BlockId::AIR);
    auto drops = world.takeSupportDrops();
    return world.getBlock(4,241,5) == BlockId::AIR && drops.size() == 1 &&
           drops[0].first == glm::ivec3(4,241,5) && drops[0].second.id == expected;
}

bool checkShape(const World& world, bool full) {
    auto hits = [&](double height) {
        auto hit = world.raycast({5.5,240+height,7.5},{0,0,-1},4);
        return hit && hit->blockPos == glm::ivec3(5,240,5) && hit->distance == 1.5;
    };
    const auto id = static_cast<BlockId>(Plugins::FIRST_CONTENT_ID);
    const auto& registry = world.registry();
    if (isFlammable(id, registry) != full || burnOdds(id, registry) != (full ? 75 : 0) ||
        BlockBehaviorRegistry::canSurvive(BlockId::CACTUS_BLOCK, id, registry) != full ||
        blockModelBoxes(id, registry).boxes[0].max.y != (full ? 1.f : .5f) ||
        blockCollisionHeight(id, registry) != (full ? 1.f : .5f)) return false;
    return hits(0.75) == full && hits(0.25) && world.supportsFace({5,240,5},FaceDir::TOP) == full;
}
}

int main() try {
    auto full = customWorld(1);
    auto half = customWorld(.5f);
    if (!checkDrops(*half, ItemId::BREAD) || !checkDrops(*full, ItemId::APPLE)) return 9;
    if (!checkNestedCommit(*full)) throw std::runtime_error("Nested mutation order");
    if (!checkMemoryWorld()) throw std::runtime_error("In-memory saves and retirement");
    if (!checkStructureEntities()) throw std::runtime_error("Synchronous structure entities");
    const auto revision = full->findResidentChunk(0, 0)->blockRevision();
    auto invalid = full->beginBlockEditBatch();
    invalid.setBlock({5,240,5}, BlockId::AIR);
    invalid.setBlock({16,240,5}, BlockId::STONE);
    if (invalid.commit() || !checkShape(*full, true) ||
        full->findResidentChunk(0, 0)->blockRevision() != revision) return 8;
    if (!checkShape(*full, true) || !checkShape(*half, false)) return 5;
    full = customWorld(1);
    if (!checkShape(*half, false) || !checkShape(*full, true)) return 6;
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
} catch (const std::exception& error) {
    std::fprintf(stderr, "%s\n", error.what());
    return 7;
}
