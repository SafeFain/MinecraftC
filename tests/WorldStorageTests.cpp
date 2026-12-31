#include "TestSupport.h"
#include "entity/EntityLogic.h"
#ifdef WORLD_CLIENT_FIXTURE
#include "plugins/ContentMutation.h"
#endif
#include "game/SaveStore.h"
#include "world/WorldContent.h"
#include "world/WorldGenContext.h"

#include <fstream>
#include <iterator>
#include <string_view>

namespace {
void require(bool ok, const char* message) {
    if (!ok) throw std::runtime_error(message);
}

std::string bytes(const std::filesystem::path& path) {
    std::ifstream stream(path, std::ios::binary);
    if (!stream) throw std::runtime_error("Missing fixture");
    return {std::istreambuf_iterator<char>(stream), std::istreambuf_iterator<char>()};
}

void verifyRejected(SaveStore& store) {
    const auto file = store.worldDirectory() / "chunks/c.-1.2.bin";
    const auto before = bytes(file);
    bool failed = false;
    try { (void)store.loadChunkLoadBundle(-1, 2, WorldGenContext::GENERATION_VERSION); }
    catch (const std::runtime_error&) { failed = true; }
    require(failed && bytes(file) == before, "Durable failure must propagate without rewriting");
}

void pluginCase(std::string_view mode, const std::filesystem::path& path) {
    const bool writing = mode == "write";
    const bool updated = mode == "verify";
    const uint16_t raw = Plugins::FIRST_CONTENT_ID + (writing || updated ? 0 : 17);
    const auto block = static_cast<BlockId>(raw);
    const auto item = static_cast<ItemId>(raw);
    WorldContent content;
    if (mode != "missing") {
        content.requirements.emplace_back("sample", "1");
        content.blocks[raw].key = "sample:stone";
        content.blocks[raw].name = "Sample";
        content.items[raw].key = "sample:gem";
    }
#ifdef WORLD_CLIENT_FIXTURE
    auto& registry = Plugins::mutableContentState();
    registry.requirements = std::move(content.requirements);
    registry.blocks = std::move(content.blocks);
    registry.items = std::move(content.items);
    if (mode != "missing") {
        registry.blocks.at(raw).properties.id = block;
        registry.validBlocks[raw] = registry.validItems[raw] = 1;
    }
    Plugins::freezeContent();
    SaveStore store(path);
#else
    SaveStore store(path, freezeWorldContent(std::move(content)));
#endif
    if (mode == "missing") return verifyRejected(store);
    constexpr auto version = WorldGenContext::GENERATION_VERSION;
    if (writing) {
        WorldMetadata::PersistedEntity dropped;
        dropped.type = static_cast<uint16_t>(EntityType::Item);
        dropped.item = {item, 2, 0};
        store.saveChunkEntities(-1, 2, {dropped});
        Redstone::PistonMotion motion;
        motion.id = 1;
        motion.base = {-1, 210, 8};
        motion.piston.facing = Redstone::Face::East;
        motion.age = 1;
        motion.moves.push_back({{0, 210, 8}, {1, 210, 8}, static_cast<uint16_t>(BlockId::STONE)});
        store.savePistonMotion(motion);
        store.saveChunkOverrides(-1, 2, {{17, block}});
        store.saveGeneratedChunk(-1, 2, std::vector<uint16_t>(Config::CHUNK_VOLUME, raw), version, 42);
        PersistedBlockEntity chest{};
        chest.localIndex = 18;
        chest.value.type = BlockEntityType::Chest;
        chest.value.chest[0] = {item, 8, 0};
        store.saveBlockEntities(-1, 2, {chest}, {{20, 3, BlockId::WATER, false, 5, 6}});
    }
    auto bundle = store.workerSession()->loadChunkLoadBundle(-1, 2, version, 42);
    require(bundle.generated && bundle.generated->at(0) == raw, "Generated palette");
    require(bundle.overrides.at(0).block == block, "Override palette");
    require(bundle.blockEntities.at(0).value.chest[0].id == item, "Item palette");
    require(bundle.ticks.at(0).sequence == 5 && bundle.ticks.at(0).remaining == 3, "Timer");
    const auto& stack = bundle.blockEntities.at(0).value.chest[0];
    require(stack.count == (updated ? 7 : 8), "Updated chest");
    const auto& drop = bundle.entities.at(0).item;
    require(drop.id == item && drop.count == (updated ? 3 : 2), "Dropped item palette");
    const auto journal = store.loadPistonMotions();
    require(journal.size() == 1 && journal[0].base.x == -1 && journal[0].age == 1, "Piston journal");
    if (mode == "update") {
        bundle.blockEntities[0].value.chest[0].count = 7;
        bundle.entities[0].item.count = 3;
        store.saveBlockEntities(-1, 2, bundle.blockEntities, bundle.ticks);
        store.saveChunkEntities(-1, 2, bundle.entities);
        store.saveChunkOverrides(-1, 2, bundle.overrides);
    }
    require(!store.loadGeneratedChunk(-1, 2, version, 43), "Stale generation fingerprint");
}
}

int main(int argc, char** argv) try {
    if (argc == 2 || argc == 3) {
        pluginCase(argv[1], argc == 3 ? argv[2] : "world-plugin-fixture");
        return 0;
    }
    TestSupport::TemporaryDirectory directory;
#ifndef WORLD_CLIENT_FIXTURE
    // Interleave worlds using the same ID for different keys. A worker copy
    // must retain its own palette even after the original store is destroyed.
    auto palette = [](uint16_t id, const char* key) {
        WorldContent content;
        content.blocks[id].key = key;
        return freezeWorldContent(std::move(content));
    };
    const auto root = directory.path();
    const auto lamp = palette(4096, "sample:lamp");
    const auto stone = palette(4096, "sample:stone");
    SaveStore(root / "a", lamp).saveChunkOverrides(0, 0, {{0, BlockId(4096)}});
    auto worker = SaveStore(root / "a", palette(4100, "sample:lamp")).workerSession();
    SaveStore(root / "b", stone).saveChunkOverrides(0, 0, {{0, BlockId(4096)}});
    require(worker->loadChunkOverrides(0, 0).at(0).block == BlockId(4100), "Worker lost palette");
    bool refused = false;
    try { (void)SaveStore(root / "b", lamp).loadChunkOverrides(0, 0); }
    catch (const std::runtime_error&) { refused = true; }
    require(refused, "Same numeric ID bypassed namespaced content checks");
#endif
    SaveStore store(directory.path());
    store.saveChunkOverrides(-1, 2, {{17, BlockId::STONE}});
    require(store.loadChunkOverrides(-1, 2).at(0).block == BlockId::STONE, "Round trip");
    std::ofstream(directory.path() / "chunks/c.-1.2.bin", std::ios::binary) << "truncated";
    verifyRejected(store);
    return 0;
} catch (...) { return TestSupport::reportUnhandledException("world_storage"); }
