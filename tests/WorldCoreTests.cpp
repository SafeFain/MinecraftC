#include "TestSupport.h"
#include "threading/ThreadPool.h"
#include "world/WorldRuntime.h"
#include "world/WorldContent.h"
#include "world/WorldStorage.h"

#include <chrono>
#include <mutex>
#include <thread>

#include <type_traits>

template<class T> concept ExposesChunkCreation = requires(T& w) { w.getChunk(0, 0); };
template<class T> concept ExposesRetirement = requires(T& w) { w.unloadChunk(0, 0); };
template<class T> concept ExposesGeneration = requires(T& w) { w.generateChunk(0, 0); };
static_assert(!std::is_base_of_v<World, WorldRuntime>);
static_assert(!std::is_convertible_v<WorldRuntime&, World&>);
static_assert(!ExposesChunkCreation<WorldRuntime> && !ExposesRetirement<WorldRuntime>);
static_assert(!ExposesGeneration<WorldRuntime>);
static_assert(ExposesGeneration<World> && ExposesRetirement<World>);
static_assert(std::is_same_v<decltype(std::declval<WorldRuntime&>().getBlockEntity({})), const BlockEntity*>);
static_assert(std::is_same_v<decltype(std::declval<WorldRuntime&>().findResidentChunk(0, 0)), const Chunk*>);

namespace {
// An in-memory durable partition. Deliberately omit the regenerable base
// cache to exercise the generation path after every residency change.
class MemoryStorage final : public IWorldStorage, public std::enable_shared_from_this<MemoryStorage> {
public:
    struct ReadFailure : std::runtime_error {
        ReadFailure() : std::runtime_error("Injected durable partition error") {}
    };
    bool failReads = false;
    struct WriteFailure : std::runtime_error {
        WriteFailure() : std::runtime_error("Injected durable write failure") {}
    };
    mutable bool failNextWrite = false;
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
        if (failNextWrite && x == -1 && z == 1) {
            failNextWrite = false;
            throw WriteFailure();
        }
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
    try { freezeWorldContent(std::move(invalid)); }
    catch (const std::invalid_argument&) { rejected = true; }
    require(rejected, "Native code accepted in a standalone registry");

    WorldContent content;
    content.requirements.emplace_back("sample", "1");
    auto& lamp = content.blocks[Plugins::FIRST_CONTENT_ID];
    lamp.key = "sample:lamp";
    lamp.name = "Lamp";
    lamp.emission = 13;
    lamp.properties.solid = true;
    auto lights = freezeWorldContent(std::move(content));
    WorldContent other;
    auto& stone = other.blocks[Plugins::FIRST_CONTENT_ID];
    stone.key = "other:stone";
    stone.name = "Stone";
    stone.properties.solid = true;
    auto rocks = freezeWorldContent(std::move(other));
    require(lights->blocks.at(4096).emission == 13 && rocks->blocks.at(4096).emission == 0,
            "Freezing another registry changed existing content");
    ThreadPool pool(2);
    // Pausing unrelated work must not stall an instance reset or teardown.
    std::promise<void> release;
    auto unrelated = pool.enqueue([ready = release.get_future().share()] { ready.wait(); });
    auto close = std::async(std::launch::async, [&] {
        WorldRuntime temporary(rocks);
        temporary.setThreadPool(&pool);
        temporary.resetForNewSeed(37);
    });
    const auto status = close.wait_for(std::chrono::seconds(3));
    release.set_value();
    unrelated.get();
    close.get();
    require(status == std::future_status::ready, "World drained unrelated work");
    // The streamer stages generated entities before applying player edits.
    // A cold reload must restore contents without reviving a removed chest.
    {
        WorldRuntime terrain;
        terrain.setThreadPool(&pool);
        terrain.streaming.setRenderDistance(1);
        terrain.resetForNewSeed(42, WorldType::Normal);
        const glm::ivec3 p{-143,98,31};
        const auto visit = [&](bool nearHut) {
            const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(15);
            do {
                terrain.streaming.update({nearHut ? -142.5 : 497.5,98.,31.5},1);
                terrain.streaming.enqueueGeneration();
                terrain.streaming.waitForInitialGeneration(10);
                terrain.streaming.processCompletedGenerations();
                const auto* chunk = terrain.findResidentChunk(-9,1);
                if (nearHut ? chunk && chunk->hasBaseSnapshot() : !chunk) return;
            } while (std::chrono::steady_clock::now() < deadline);
            throw std::runtime_error("Hut residency timeout");
        };
        visit(true);
        require(terrain.getBlockEntity(p), "Generated hut chest missing");
        auto chest = *terrain.getBlockEntity(p);
        chest.chest[0] = {ItemId::APPLE,3,0};
        terrain.edits.commitContainer(p, std::move(chest));
        visit(false);
        visit(true);
        const auto* restored = terrain.getBlockEntity(p);
        require(restored && restored->chest[0].id == ItemId::APPLE &&
                restored->chest[0].count == 3, "Streaming lost an in-memory chest");
        terrain.setBlock(p.x,p.y,p.z,BlockId::AIR);
        visit(false);
        visit(true);
        require(terrain.getLoadedBlock(p.x,p.y,p.z) == BlockId::AIR &&
                !terrain.getBlockEntity(p), "Streaming revived a removed chest");
    }
    auto storage = std::make_shared<MemoryStorage>();
    WorldRuntime world(lights);
    world.setSaveStore(storage.get());
    world.setThreadPool(&pool);
    world.resetForNewSeed(999, WorldType::Superflat);
    const IBlockView& read = world;
    require(read.getBlock(-1, 80, 16) == BlockId::AIR &&
            !read.getLoadedBlock(-1, 80, 16) && !world.findResidentChunk(-1, 1),
            "Reading an unknown negative chunk must not allocate it");
    Config::RENDER_DISTANCE = 0;
    const auto load = [&](WorldRuntime& terrain) {
        terrain.streaming.update({-8.5, 64.0, 20.5}, 1);
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(15);
        do {
            terrain.streaming.enqueueGeneration();
            terrain.streaming.waitForInitialGeneration(5);
            terrain.streaming.processCompletedGenerations();
            if (terrain.isGeneratedAt(-8, 20)) return;
        } while (std::chrono::steady_clock::now() < deadline);
        throw std::runtime_error("Chunk loading timed out");
    };
    load(world);
    require(read.getLoadedBlock(-8, 210, 20) == BlockId::AIR, "Generated air");
    const glm::ivec3 chest(-7, 210, 20);
    world.setBlock(chest.x, chest.y, chest.z, BlockId::CHEST);
    world.saves.beginModifiedChunkAutosave();
    require(world.saves.flushModifiedChunks(), "Chest setup did not flush");
    require(world.getBlockEntity(chest) && !world.hasModifiedChunks(),
            "A container query marked the world dirty");
    world.setBlock(chest.x, chest.y, chest.z, BlockId::AIR);
    IPlayerWorld& player = world;
    player.setBlock(-8, 210, 20, static_cast<BlockId>(Plugins::FIRST_CONTENT_ID));
    require(world.getBlockLight(-8, 210, 20) == 13, "Registry emission");
    {
        WorldRuntime second(rocks);
        second.setThreadPool(&pool);
        second.resetForNewSeed(999, WorldType::Superflat);
        load(second);
        auto stale = second.edits.beginBlockEditBatch();
        stale.setBlock({-8,210,20}, BlockId::STONE);
        second.resetForNewSeed(1000, WorldType::Superflat);
        load(second);
        const auto revision = second.findResidentChunk(-1,1)->blockRevision();
        require(!stale.commit() && second.getLoadedBlock(-8,210,20) == BlockId::AIR &&
                second.findResidentChunk(-1,1)->blockRevision() == revision,
                "Batch from an earlier world modified the new seed");
        auto beforeReplica = second.edits.beginBlockEditBatch();
        beforeReplica.setBlock({-8,210,20}, BlockId::STONE);
        second.setReplicaMode(true);
        second.setReplicaMode(false);
        require(!beforeReplica.commit(), "Batch survived authority change");
        second.setBlock(-8, 210, 20, static_cast<BlockId>(Plugins::FIRST_CONTENT_ID));
        require(second.getBlockLight(-8, 210, 20) == 0 && world.getBlockLight(-8, 210, 20) == 13,
                "Two worlds resolved the same number through the same registry");
    }
    player.setBlock(-8, 210, 20, BlockId::STONE);
    require(world.getBlockLight(-8, 210, 20) == 0, "Light removal");
    ButtonState button;
    button.material = DoorMaterial::Iron;
    button.attachment = FaceDir::TOP;
    require(player.placeButton({-8, 211, 20}, button) &&
            player.activateButton({-8, 211, 20}), "Button placement");
    world.ticks.tickInteractiveBlocks([](const auto&) { return false; });
    storage->failNextWrite = true;
    bool retried = false;
    // A generated chunk remains pinned until its asynchronous cache write
    // has been acknowledged by the owner thread.
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
    do {
        world.streaming.enqueueGeneration();
        world.streaming.processCompletedGenerations();
        try {
            world.streaming.update({300.5, 64.0, 20.5}, 1);
        } catch (const MemoryStorage::WriteFailure&) {
            require(!retried && world.findResidentChunk(-1, 1) &&
                    read.getBlock(-8, 210, 20) == BlockId::STONE &&
                    world.hasModifiedChunks(), "Write failure discarded resident edits");
            retried = true;
        }
        if (!world.findResidentChunk(-1, 1)) break;
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    } while (std::chrono::steady_clock::now() < deadline);
    require(retried, "Retirement skipped the failing write");
    require(!world.findResidentChunk(-1, 1), "Old resident was not retired");
    const auto saved = storage->loadChunkLoadBundle(-1, 1, 0, 0);
    require(!saved.overrides.empty() && !saved.blockEntities.empty(), "Retirement lost durable edits");
    load(world);
    require(read.getBlock(-8, 210, 20) == BlockId::STONE &&
            decodeButton(read.getBlock(-8, 211, 20), button) && button.pressed, "Button reload");
    for (int i = 0; i < 32; ++i)
        world.ticks.tickInteractiveBlocks([](const auto&) { return false; });
    require(decodeButton(read.getBlock(-8, 211, 20), button) && !button.pressed, "Button release");
    player.setBlock(-7, 210, 20, BlockId::WATER);
    world.ticks.tickFluids(1000);
    require(isWater(read.getBlock(-7, 209, 20)), "Fluid fall");
    world.saves.flushModifiedChunks();
    world.resetForNewSeed(999, WorldType::Superflat);
    storage->failReads = true;
    rejected = false;
    try { load(world); }
    catch (const MemoryStorage::ReadFailure&) { rejected = true; }
    require(rejected && !world.isGeneratedAt(-8, 20), "Read error published an unmodified chunk");
    return 0;
} catch (...) { return TestSupport::reportUnhandledException("world_core"); }
