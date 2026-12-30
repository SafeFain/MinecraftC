#include "TestSupport.h"
#include "threading/ThreadPool.h"
#include "world/World.h"
#include "world/WorldContent.h"
#include "world/WorldStorage.h"

#include <chrono>
#include <mutex>
#include <thread>

namespace {
// An in-memory durable partition. Deliberately omit the regenerable base
// cache to exercise the generation path after every residency change.
class MemoryStorage final : public IWorldStorage, public std::enable_shared_from_this<MemoryStorage> {
public:
    struct ReadFailure : std::runtime_error {
        ReadFailure() : std::runtime_error("Injected durable partition error") {}
    };
    bool failReads = false;
    std::shared_ptr<const IWorldStorage> workerSession() const override { return shared_from_this(); }
    const std::filesystem::path& worldDirectory() const override { return root; }
    void indexNetherPortal(const glm::ivec3&) const override {}
    std::vector<glm::ivec3> netherPortalsNear(const glm::dvec3&, int) const override { return {}; }
    void saveGeneratedChunk(int, int, const std::vector<uint16_t>&, uint32_t, uint64_t) const override {}
    std::optional<std::vector<uint16_t>> loadGeneratedChunk(int, int, uint32_t, uint64_t) const override {
        return std::nullopt;
    }
    void saveChunkOverrides(int x, int z, const std::vector<BlockOverride>& edits) const override {
        std::lock_guard lock(mutex);
        saved[{x,z}].overrides = edits;
    }
    void saveBlockEntities(int x, int z, const std::vector<PersistedBlockEntity>& entities,
                           const std::vector<SavedBlockTick>& ticks) const override {
        std::lock_guard lock(mutex);
        auto& chunk = saved[{x,z}];
        chunk.blockEntities = entities;
        chunk.ticks = ticks;
    }
    ChunkLoadBundle loadChunkLoadBundle(int x, int z, uint32_t, uint64_t) const override {
        std::lock_guard lock(mutex);
        if (failReads) throw ReadFailure();
        return saved[{x,z}];
    }
    std::vector<BlockOverride> loadChunkOverrides(int x, int z) const override {
        return loadChunkLoadBundle(x, z, 0, 0).overrides;
    }
    std::vector<PersistedBlockEntity> loadBlockEntities(int x, int z,
        std::vector<SavedBlockTick>* out) const override {
        auto chunk = loadChunkLoadBundle(x, z, 0, 0);
        if (out) *out = chunk.ticks;
        return chunk.blockEntities;
    }
    void savePistonMotion(const Redstone::PistonMotion&) const override { throw std::logic_error("Unexpected journal"); }
    void erasePistonMotion(uint64_t) const override { throw std::logic_error("Unexpected journal"); }
    std::vector<Redstone::PistonMotion> loadPistonMotions() const override { return {}; }

private:
    std::filesystem::path root;
    mutable std::mutex mutex;
    mutable std::map<std::pair<int, int>, ChunkLoadBundle> saved;
};

void require(bool ok, const char* message) {
    if (!ok) throw std::runtime_error(message);
}
}

int main() try {
    WorldContent invalid;
    invalid.entities[5000].key = "sample:native";
    invalid.entities[5000].callback = [](uint32_t, const MC_EntitySnapshot&, MC_EntityIntent&) {};
    bool rejected = false;
    try { installWorldContent(std::move(invalid)); }
    catch (const std::invalid_argument&) { rejected = true; }
    require(rejected, "Native code accepted in a standalone registry");

    WorldContent content;
    content.requirements.emplace_back("sample", "1");
    auto& lamp = content.blocks[Plugins::FIRST_CONTENT_ID];
    lamp.key = "sample:lamp";
    lamp.name = "Lamp";
    lamp.emission = 13;
    lamp.properties.solid = true;
    installWorldContent(std::move(content));
    rejected = false;
    try { installWorldContent({}); }
    catch (const std::logic_error&) { rejected = true; }
    require(rejected, "Frozen definitions were replaced");
    ThreadPool pool(2);
    auto storage = std::make_shared<MemoryStorage>();
    World world;
    world.setSaveStore(storage.get());
    world.setThreadPool(&pool);
    world.resetForNewSeed(999, WorldType::Superflat);
    const IBlockView& read = world;
    require(read.getBlock(-1, 80, 16) == BlockId::AIR &&
            !read.getLoadedBlock(-1, 80, 16) && !world.findResidentChunk(-1, 1),
            "Reading an unknown negative chunk must not allocate it");
    Config::RENDER_DISTANCE = 0;
    const auto load = [&] {
        world.update({-8.5, 64.0, 20.5}, 1);
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(15);
        do {
            world.enqueueGeneration();
            world.waitForInitialGeneration(5);
            world.processCompletedGenerations();
            if (world.isGeneratedAt(-8, 20)) return;
        } while (std::chrono::steady_clock::now() < deadline);
        throw std::runtime_error("Chunk loading timed out");
    };
    load();
    require(read.getLoadedBlock(-8, 210, 20) == BlockId::AIR, "Generated air");
    IPlayerWorld& player = world;
    player.setBlock(-8, 210, 20, static_cast<BlockId>(Plugins::FIRST_CONTENT_ID));
    require(world.getBlockLight(-8, 210, 20) == 13, "Registry emission");
    player.setBlock(-8, 210, 20, BlockId::STONE);
    require(world.getBlockLight(-8, 210, 20) == 0, "Light removal");
    ButtonState button;
    button.material = DoorMaterial::Iron;
    button.attachment = FaceDir::TOP;
    require(player.placeButton({-8, 211, 20}, button) &&
            player.activateButton({-8, 211, 20}), "Button placement");
    world.tickInteractiveBlocks([](const auto&) { return false; });
    // A generated chunk remains pinned until its asynchronous cache write
    // has been acknowledged by the owner thread.
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
    do {
        world.enqueueGeneration();
        world.processCompletedGenerations();
        world.update({300.5, 64.0, 20.5}, 1);
        if (!world.findResidentChunk(-1, 1)) break;
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    } while (std::chrono::steady_clock::now() < deadline);
    require(!world.findResidentChunk(-1, 1), "Old resident was not retired");
    const auto saved = storage->loadChunkLoadBundle(-1, 1, 0, 0);
    require(!saved.overrides.empty() && !saved.blockEntities.empty(), "Retirement lost durable edits");
    load();
    require(read.getBlock(-8, 210, 20) == BlockId::STONE &&
            decodeButton(read.getBlock(-8, 211, 20), button) && button.pressed, "Button reload");
    for (int i = 0; i < 32; ++i)
        world.tickInteractiveBlocks([](const auto&) { return false; });
    require(decodeButton(read.getBlock(-8, 211, 20), button) && !button.pressed, "Button release");
    player.setBlock(-7, 210, 20, BlockId::WATER);
    world.tickFluids(1000);
    require(isWater(read.getBlock(-7, 209, 20)), "Fluid fall");
    world.flushModifiedChunks();
    world.resetForNewSeed(999, WorldType::Superflat);
    storage->failReads = true;
    rejected = false;
    try { load(); }
    catch (const MemoryStorage::ReadFailure&) { rejected = true; }
    require(rejected && !world.isGeneratedAt(-8, 20), "Read error published an unmodified chunk");
    return 0;
} catch (...) { return TestSupport::reportUnhandledException("world_core"); }
