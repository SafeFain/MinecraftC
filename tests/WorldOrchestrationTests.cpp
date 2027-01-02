#include "WorldRuntimeFixture.h"
#include "world/ChunkMeshState.h"
#include "TestSupport.h"
#include "HeavenContentFixture.h"
// World orchestration tests: exercise the World facade's state transitions
// (chunk streaming, async generation handoff, persistence queues, mesh
// revision handoff, fluid ticks, seed reset) through the public API. These
// tests lock in the current orchestration behavior and serve as the
// regression net for the World.cpp component split.

#include "world/WorldRuntime.h"
#include "world/BlockTimeline.h"
#include "Config.h"
#include "game/SaveStore.h"
#include "renderer/ChunkMeshDevice.h"
#include "threading/ThreadPool.h"
#include "world/Chunk.h"
#include "world/ChunkStore.h"
#include "world/FluidLogic.h"
#include "world/WorldPersistence.h"
#include "OverworldStructureFixtures.h"

#include <glm/glm.hpp>

#include <chrono>
#include <condition_variable>
#include <atomic>
#include <cstdlib>
#include <algorithm>
#include <filesystem>
#include <future>
#include <iomanip>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

namespace {

void require(bool condition, const char* message) {
    if (!condition) {
        std::cerr << "FAILED: " << message << '\n';
        std::exit(1);
    }
}

class StubRenderer final : public IChunkMeshDevice {
public:
    int uploadCount = 0;
    int releaseCount = 0;
    bool slowRelease = false;
    size_t lastUploadBytes = 0;

    void uploadChunkMesh(ChunkMesh& mesh) override {
        ++uploadCount;
        lastUploadBytes = mesh.uploadBytes();
    }
    void releaseChunkMesh(ChunkMesh&) override {
        if (slowRelease) std::this_thread::sleep_for(std::chrono::milliseconds(5));
        ++releaseCount;
    }
};

// Worker tasks hold raw World pointers; drain them before the World goes out
// of scope (mirrors the loading-gate drain in the application).
void drainWorkers(WorldRuntime& world, ThreadPool& pool) {
    const auto deadline=std::chrono::steady_clock::now()+std::chrono::seconds(60);
    while(std::chrono::steady_clock::now()<deadline) {
        world.streaming.processCompletedGenerations();
        if (pool.idle()) return;
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    require(false, "worker tasks drain before world teardown");
}

// Stream toward the current render target until the loading gate opens.
// The gate is trivially "ready" for an empty target (freshly reset world),
// so always run at least one update to build the desired-chunk set.
void loadTarget(WorldRuntime& world) {
    int frames = 0;
    do {
        world.streaming.update({0.5, 64.0, 0.5});
        world.streaming.enqueueGeneration();
        world.streaming.processCompletedGenerations();
        ++frames;
    } while (!world.streaming.streamingTargetReady() && frames < 400);
    require(world.streaming.streamingTargetReady(), "streaming reaches the render target");
}

// Generate every chunk in the target and apply completed generations.
// enqueueGeneration uses a bounded worker-count window, so keep
// feeding the pipeline until the whole target is generated and idle.
void generateTarget(WorldRuntime& world, ThreadPool& pool) {
    // The former poll-count cap excluded time spent applying generation and
    // lighting. Bound the whole slow integration phase, including that work.
    const auto deadline=std::chrono::steady_clock::now()+std::chrono::seconds(60);
    while(std::chrono::steady_clock::now()<deadline) {
        world.streaming.enqueueGeneration();
        world.streaming.processCompletedGenerations();
        const auto progress = world.streaming.generationProgress();
        if (progress.total > 0 && progress.completed == progress.total &&
            pool.idle()) {
            world.streaming.processCompletedGenerations(true,0.0);
            for(const auto* chunk:world.getSimulationChunks())
                require(world.chunkState(chunk->cx,chunk->cz)==World::QueryState::Known,
                        "worker completed without main-thread simulation handoff");
            break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    const auto progress = world.streaming.generationProgress();
    if(progress.total==0||progress.completed!=progress.total||!pool.idle())
        std::cerr<<"generation deadline: completed="<<progress.completed<<'/'<<progress.total
                 <<" pending workers="<<pool.pendingCount()<<" idle="<<pool.idle()<<'\n';
    require(progress.total > 0 && progress.completed == progress.total&&pool.idle(),
            "all target chunks finish generating");
}

void testAdaptiveGenerationBudget() {
    std::vector<size_t> workerCounts;
    for(size_t workers=0;workers<=64;++workers)workerCounts.push_back(workers);
    workerCounts.push_back(std::numeric_limits<size_t>::max());
    int previousPlaying=0,previousLoading=0;
    for (size_t workers : workerCounts) {
        const int playing=Config::chunkGenerationTasksInFlight(workers);
        const int loading=Config::chunkGenerationTasksInFlight(workers,true);
        require(playing>0 && loading>=playing && size_t(loading)<=std::max(size_t(1),workers),
                "generation budgets must remain nonempty and bounded by available workers");
        require(playing<=Config::CHUNK_GEN_TASKS_IN_FLIGHT_MAX &&
                loading<=Config::LOADING_CHUNK_GEN_TASKS_IN_FLIGHT_MAX,
                "generation budgets must respect configured memory limits");
        require(playing>=previousPlaying && loading>=previousLoading,
                "adding workers cannot reduce either generation window");
        if(workers>1)require(size_t(loading)<workers,
                "generation must leave capacity for meshing and LOD");
        previousPlaying=playing;previousLoading=loading;
    }

    const int previousDistance = Config::RENDER_DISTANCE;
    Config::RENDER_DISTANCE = 8;
    for (const bool singletons : {false, true}) {
        ThreadPool pool(8);
        WorldRuntime world;
        world.setThreadPool(&pool);
        world.resetForNewSeed(42, WorldType::Superflat);
        world.streaming.update({0.5, 64.0, 0.5}, 160);
        // Isolate CPU scheduling from the independent cache-read window.
        // Alternating columns cannot form a complete 3x3 region.
        for (const Chunk* column : world.getSimulationChunks()) {
            Chunk* chunk = WorldRuntimeFixture::chunk(world, column->cx, column->cz);
            chunk->cacheChecked = true;
            if (singletons && (chunk->cx % 2 != 0 || chunk->cz % 2 != 0))
                chunk->generated = true;
        }

        // Hold every worker so queued task counts are deterministic. Repeat
        // after completion to ensure both generation paths release their slots.
        for (int wave = 0; wave < 2; ++wave) {
            std::promise<void> release;
            const auto gate = release.get_future().share();
            std::mutex barrierMutex;
            std::condition_variable barrier;
            int started = 0;
            for (int i = 0; i < 8; ++i) {
                pool.enqueuePriority([&started, &barrierMutex, &barrier, gate] {
                    { std::lock_guard<std::mutex> lock(barrierMutex); ++started; }
                    barrier.notify_one();
                    gate.wait();
                }, std::numeric_limits<int>::max());
            }
            std::unique_lock<std::mutex> lock(barrierMutex);
            require(barrier.wait_for(lock, std::chrono::seconds(5), [&] { return started == 8; }),
                    "generation test workers did not reach barrier");
            lock.unlock();

            world.streaming.enqueueGeneration();
            const auto playingJobs = pool.pendingCount();
            require(playingJobs > 0 && playingJobs <= pool.threadCount(),
                    "generation must use a bounded nonempty worker window");
            world.streaming.enqueueGeneration();
            require(pool.pendingCount() == playingJobs,
                    "repeated playing enqueue exceeded the generation window");
            world.streaming.enqueueGeneration(true);
            const auto loadingJobs = pool.pendingCount();
            require(loadingJobs >= playingJobs && loadingJobs <= pool.threadCount(),
                    "loading must preserve or expand the bounded generation window");
            world.streaming.enqueueGeneration(true);
            world.streaming.enqueueGeneration();
            require(pool.pendingCount() == loadingJobs,
                    "loading/playing transition duplicated or exceeded in-flight tasks");
            release.set_value();
            pool.waitIdle();
        }
        drainWorkers(world, pool);
    }
    Config::RENDER_DISTANCE = previousDistance;
}

bool isChunkActive(const WorldRuntime& world, int cx, int cz) {
    for (const Chunk* chunk : world.getActiveChunks()) {
        if (chunk->cx == cx && chunk->cz == cz) return true;
    }
    return false;
}

// 1. Streaming: chunks load around the player, edits persist, and a far
// teleport unloads old chunks while saving their pending state.
void testChunkStreaming() {
    const auto root = std::filesystem::temp_directory_path() /
                      "minecraftc-world-orch-streaming";
    std::filesystem::remove_all(root);
    std::filesystem::create_directories(root);
    {
        SaveStore store(root);
        ThreadPool pool(2);
        WorldRuntime world;
        world.setThreadPool(&pool);
        world.setSaveStore(&store);
        // This scenario owns streaming/retirement and edited persistence;
        // terrain distribution is covered by the generation scenarios.
        world.resetForNewSeed(1001,WorldType::Superflat);

        loadTarget(world);
        generateTarget(world, pool);
        require(isChunkActive(world, 0, 0), "spawn chunk is active");
        const int surface = world.getSurfaceY(0, 0);
        require(Config::isValidWorldY(surface),
                "surface query returns a valid height");

        // A player edit lands in the autosave queue and round-trips to disk.
        world.setBlock(0, surface + 1, 0, BlockId::STONE);
        require(world.hasModifiedChunks(), "block edit registers modified chunks");
        world.saves.beginModifiedChunkAutosave();
        world.saves.flushModifiedChunks();
        require(!world.hasModifiedChunks(), "flush empties the modified queues");
        bool found = false;
        for (const auto& entry : store.loadChunkOverrides(0, 0)) {
            if (entry.block == BlockId::STONE) {
                found = true;
                break;
            }
        }
        require(found, "override round-trips through SaveStore");

        // A second edit is left unsaved; unloading must persist it.
        world.setBlock(1, surface + 1, 1, BlockId::COBBLESTONE);
        const uint64_t revisionBefore = world.streamingRevision();
        int frames = 0;
        while (isChunkActive(world, 0, 0) && frames < 3000) {
            world.streaming.update({100000.0, 64.0, 100000.0});
            world.streaming.enqueueGeneration();
            world.streaming.processCompletedGenerations();
            ++frames;
        }
        require(frames < 3000, "old chunks unload after a far teleport");
        require(world.streamingRevision() != revisionBefore,
                "streaming revision bumps when the target changes");
        bool cobble = false;
        for (const auto& entry : store.loadChunkOverrides(0, 0)) {
            if (entry.block == BlockId::COBBLESTONE) {
                cobble = true;
                break;
            }
        }
        require(cobble, "unload persists unsaved overrides");
        drainWorkers(world, pool);
    }
    std::filesystem::remove_all(root);
}

// 2. Generated base caches round-trip asynchronously and do not trigger a
// second terrain generation on reopen.
void testAsyncGeneratedCacheRoundTrip() {
    const int oldRenderDistance = Config::RENDER_DISTANCE;
    Config::RENDER_DISTANCE = 0;
    const auto root = std::filesystem::temp_directory_path() /
                      "minecraftc-world-orch-generated-cache";
    std::filesystem::remove_all(root);
    std::filesystem::create_directories(root);
    SaveStore store(root);
    std::vector<uint16_t> original;
    {
        ThreadPool pool(2);
        WorldRuntime world;
        world.setThreadPool(&pool);
        world.setSaveStore(&store);
        world.resetForNewSeed(424242);
        const auto deadline=std::chrono::steady_clock::now()+std::chrono::seconds(15);
        while(std::chrono::steady_clock::now()<deadline) {
            world.streaming.update({0.5, 64.0, 0.5}, 1);
            world.streaming.enqueueGeneration();
            world.streaming.processCompletedGenerations();
            const auto progress = world.streaming.generationProgress();
            if (progress.total == 1 && progress.completed == 1 && pool.idle()) break;
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        require(world.streaming.generationProgress().total==1&&world.streaming.generationProgress().completed==1&&pool.idle(), "single chunk generation completes for cache test");
        const Chunk* chunk = WorldRuntimeFixture::chunk(world, 0, 0);
        require(chunk != nullptr && chunk->generated.load(),
                "generated chunk is available for cache snapshot");
        ChunkEntityLoadData prepared;
        require(world.takePrefetchedChunkEntities(0, 0, prepared) && prepared.villageSpawns &&
                prepared.villageSpawns->size() == world.villageSpawnsForChunk(0, 0).size(),
                "generation miss carries a prepared village query");
        require(!world.takePrefetchedChunkEntities(0, 0, prepared), "consume population only once");
        original.assign(chunk->rawBlocks(),
                        chunk->rawBlocks() + Config::CHUNK_VOLUME);
        world.streaming.persistGeneratedChunks();
        require(std::filesystem::exists(root / "generated" / "g.0.0.bin"),
                "generated chunk cache is written asynchronously");
    }

    const auto cachePath = root / "generated" / "g.0.0.bin";
    require(std::filesystem::file_size(cachePath) <
                static_cast<uintmax_t>(Config::CHUNK_VOLUME + 128),
            "generated terrain cache uses the compact encoding when useful");

    {
        ThreadPool pool(2);
        WorldRuntime reopened;
        reopened.setThreadPool(&pool);
        reopened.setSaveStore(&store);
        reopened.resetForNewSeed(424242);
        const auto deadline=std::chrono::steady_clock::now()+std::chrono::seconds(15);
        while(std::chrono::steady_clock::now()<deadline) {
            reopened.streaming.update({0.5, 64.0, 0.5}, 1);
            reopened.streaming.enqueueGeneration();
            reopened.streaming.processCompletedGenerations();
            const auto progress = reopened.streaming.generationProgress();
            if (progress.total == 1 && progress.completed == 1 &&
                progress.cacheHits == 1) break;
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        require(reopened.streaming.generationProgress().total==1&&reopened.streaming.generationProgress().completed==1&&reopened.streaming.generationProgress().cacheHits==1, "cached chunk is published without regeneration");
        ChunkEntityLoadData prepared;
        require(reopened.takePrefetchedChunkEntities(0, 0, prepared) && prepared.villageSpawns &&
                prepared.villageSpawns->size() == reopened.villageSpawnsForChunk(0, 0).size(),
                "base cache hit also carries a prepared village query");
        const Chunk* cached = WorldRuntimeFixture::chunk(reopened, 0, 0);
        require(cached != nullptr && cached->generated.load(),
                "cached chunk remains generated after publication");
        const std::vector<uint16_t> roundTrip(
            cached->rawBlocks(), cached->rawBlocks() + Config::CHUNK_VOLUME);
        require(roundTrip == original,
                "compressed cache round-trips terrain bytes exactly");
        drainWorkers(reopened, pool);
    }
    // A stale base-cache revision in a current world regenerates terrain and reapplies edits.
    store.saveGeneratedChunk(0,0,original,(WorldGenContext::GENERATION_VERSION << 16));
    const uint32_t editedIndex = 8 + 8*16 + Config::worldYToStorageY(64)*256;
    store.saveChunkOverrides(0,0,{{editedIndex,BlockId::BLACK_WOOL}});
    {
        ThreadPool pool(2);
        WorldRuntime migrated;
        migrated.setThreadPool(&pool);
        migrated.setSaveStore(&store);
        migrated.resetForNewSeed(424242);
        migrated.streaming.update({0.5,64.0,0.5},1);
        migrated.streaming.enqueueGeneration();
        generateTarget(migrated,pool);
        require(migrated.streaming.generationProgress().cacheHits == 0 &&
                migrated.getBlock(8,64,8) == BlockId::BLACK_WOOL,
                "current-world stale-cache regeneration preserves player edits");
        drainWorkers(migrated,pool);
    }
    std::filesystem::remove_all(root);
    Config::RENDER_DISTANCE = oldRenderDistance;
}

// 3. A short backtrack keeps recently explored CPU data warm, so the same
// chunk can be promoted without a cache read or a second terrain generation.
void testWarmChunkBacktrack() {
    const int oldRenderDistance = Config::RENDER_DISTANCE;
    Config::RENDER_DISTANCE = 0;
    const auto root = std::filesystem::temp_directory_path() /
                      "minecraftc-world-orch-warm-retirement";
    std::filesystem::remove_all(root);
    std::filesystem::create_directories(root);
    {
        SaveStore store(root);
        ThreadPool pool(2);
        StubRenderer renderer;
        WorldRuntime world;
        world.setThreadPool(&pool);
        world.setSaveStore(&store);
        world.resetForNewSeed(919191);

        world.streaming.update({0.5, 64.0, 0.5}, 1);
        world.streaming.enqueueGeneration();
        generateTarget(world, pool);
        Chunk* origin = WorldRuntimeFixture::chunk(world, 0, 0);
        require(origin != nullptr && origin->generated.load(),
                "origin chunk is generated before warm-cache turn");
        world.presentation.buildMeshesSync(&renderer, 1);
        require(renderer.uploadCount == 1,
                "origin mesh is uploaded before warm retirement");
        const int surface = world.getSurfaceY(0, 0);
        world.setBlock(0, surface + 1, 0, BlockId::CHEST);
        BlockEntity* chest = WorldRuntimeFixture::entity(world, {0, surface + 1, 0});
        require(chest != nullptr, "edited chest has a block entity");
        chest->chest[0] = {ItemId::BREAD, 3, 0};

        const auto retirementDeadline=std::chrono::steady_clock::now()+std::chrono::seconds(5);
        while(origin->lifecycle.load()!=Chunk::LifecycleState::Warm&&std::chrono::steady_clock::now()<retirementDeadline) {
            world.streaming.update({16.5, 64.0, 0.5}, 1);
            world.streaming.enqueueGeneration();
            world.streaming.processCompletedGenerations(false);
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
        require(origin->lifecycle.load() == Chunk::LifecycleState::Warm,
                "nearby explored chunk enters the CPU warm cache");
        require(renderer.releaseCount == 1,
                "warm retirement releases the chunk GPU mesh once");
        require(!store.loadChunkOverrides(0, 0).empty() &&
                    !store.loadBlockEntities(0, 0).empty(),
                "warm retirement saves edits and block entities");

        world.streaming.update({0.5, 64.0, 0.5}, 1);
        world.streaming.enqueueGeneration();
        world.streaming.processCompletedGenerations(false);
        Chunk* returned = WorldRuntimeFixture::chunk(world, 0, 0);
        require(returned == origin && returned->generated.load() &&
                    !returned->cacheReadInProgress.load() &&
                    returned->cacheChecked.load(),
                "warm-cache promotion reuses the existing chunk without disk I/O");
        require(world.getBlock(0, surface + 1, 0) == BlockId::CHEST,
                "warm promotion retains the edited block");
        chest = WorldRuntimeFixture::entity(world, {0, surface + 1, 0});
        require(chest != nullptr && chest->chest[0].count == 3,
                "warm promotion retains chest contents");
        chest->chest[1] = {ItemId::BREAD, 2, 0};

        world.streaming.update({100000.0, 64.0, 100000.0}, 1);
        require(!isChunkActive(world, 0, 0),
                "distant chunk is fully retired after warm promotion");
        const auto persisted = store.loadBlockEntities(0, 0);
        require(!persisted.empty() && persisted.front().value.chest[1].count == 2,
                "cold retirement saves later chest edits");
        drainWorkers(world, pool);
    }
    std::filesystem::remove_all(root);
    Config::RENDER_DISTANCE = oldRenderDistance;
}

void testRetirementSlice() {
    StubRenderer renderer;
    WorldRuntime world;
    world.streaming.setRenderDistance(1);
    world.streaming.update({0.5, 64.0, 0.5}, 0, glm::dvec3(0), 0);
    for (const auto* chunk : world.getActiveChunks())
        WorldRuntimeFixture::chunk(world, chunk->cx, chunk->cz)->generated = true;
    world.presentation.buildMeshesSync(&renderer, 5);
    require(renderer.uploadCount == 5, "retirement slice needs five resident meshes");
    renderer.slowRelease = true;
    for (int frame = 1; frame <= 5; ++frame) {
        world.streaming.update({160.5, 64.0, 0.5}, 0, glm::dvec3(0), 0);
        require(renderer.releaseCount == frame, "slow retirement must yield and resume next frame");
        require(world.streaming.streamingTargetReady() == (frame == 5),
                "pending retirement must keep the cleanup gate closed");
    }
}

void testParkedTimerRetirement() {
    BlockTimeline timeline;
    const auto key = std::pair{-1, 0};
    const auto visit = [](const auto&) {};
    timeline.events().scheduleAt({-1, 64, 0}, Redstone::EventKind::Water, 27);
    timeline.setLimited(true);
    int dirty = 0;
    timeline.updateWindow(20, [&](auto) { ++dirty; });
    require(dirty == 1 && !timeline.retire(key, 24, visit),
            "already parked timers should not trigger a second save");
    require(timeline.parked(key) && timeline.parked(key)->at(0).due == 7,
            "retirement changed the parked delay");
    timeline.touch(key, 30);
    require(timeline.retire(key, 32, visit) && timeline.parked(key)->at(0).due == 5,
            "a resumed timer must be saved again on retirement");
}

void testBudgetedWarmChunkRetirement() {
    const int oldRenderDistance = Config::RENDER_DISTANCE;
    Config::RENDER_DISTANCE = 4;
    StubRenderer renderer;
    WorldRuntime world;

    do {
        world.streaming.update({0.5, 64.0, 0.5});
    } while (!world.streaming.streamingTargetReady());
    for (const Chunk* chunk : world.getActiveChunks()) WorldRuntimeFixture::chunk(world, chunk->cx, chunk->cz)->generated = true;
    world.presentation.processCompletedMeshes(&renderer, 0);

    const int releasesBefore = renderer.releaseCount;
    world.streaming.update({16.5, 64.0, 0.5});
    const int firstFrameReleases = renderer.releaseCount - releasesBefore;
    require(firstFrameReleases <= Config::CHUNK_UNLOADS_PER_FRAME,
            "warm-cache retirement exceeded the per-frame unload budget");
    require(!world.streaming.streamingTargetReady(),
            "multi-chunk boundary cleanup was not spread across frames");

    int frames = 1;
    while (!world.streaming.streamingTargetReady() && frames < 100) {
        const int before = renderer.releaseCount;
        world.streaming.update({16.5, 64.0, 0.5});
        require(renderer.releaseCount - before <=
                    Config::CHUNK_UNLOADS_PER_FRAME,
                "continued warm-cache cleanup exceeded its frame budget");
        ++frames;
    }
    require(frames < 100, "budgeted warm-cache cleanup did not finish");
    Config::RENDER_DISTANCE = oldRenderDistance;
}

// Generation can finish between the benchmark's completion poll and idle check.
bool streamingBenchmarkReady(WorldRuntime& world, const ThreadPool& pool, bool requireCacheHit) {
    const auto progress = world.streaming.generationProgress();
    if (progress.total != 1 || progress.completed != 1 ||
        (requireCacheHit && progress.cacheHits != 1) || !pool.idle())
        return false;
    // Idle guarantees all worker completions have been published. Consume the
    // final handoff before moving away; a pending completion could otherwise
    // replace the newly retired Warm lifecycle with BoundaryLighting.
    world.streaming.processCompletedGenerations(true, 0.0);
    return world.streaming.generationProgress().lightingReady == 1;
}

void testBenchmarkGenerationHandoff() {
    const int oldRenderDistance = Config::RENDER_DISTANCE;
    Config::RENDER_DISTANCE = 0;
    ThreadPool pool(2);
    WorldRuntime world;
    world.setThreadPool(&pool);
    world.resetForNewSeed(909090, WorldType::Superflat);
    world.streaming.update({0.5, 64.0, 0.5}, 1);
    Chunk* origin = WorldRuntimeFixture::chunk(world, 0, 0);
    origin->cacheChecked = true;
    world.streaming.enqueueGeneration();
    // Deliberately finish generation without polling its main-thread handoff.
    // This reproduces a worker completing immediately after the last poll.
    pool.waitIdle();
    require(origin->generated.load() && !origin->lightingInitialized.load(),
            "benchmark regression stages an unconsumed generation completion");
    require(streamingBenchmarkReady(world, pool, false),
            "benchmark generation handoff reaches ready state");
    require(origin->lightingInitialized.load(),
            "benchmark readiness includes main-thread lighting handoff");
    world.streaming.update({16.5, 64.0, 0.5}, 1);
    world.streaming.processCompletedGenerations(false);
    require(origin->lifecycle.load() == Chunk::LifecycleState::Warm,
            "late generation completion must not overwrite benchmark warm retirement");
    world.streaming.update({0.5, 64.0, 0.5}, 1);
    require(WorldRuntimeFixture::chunk(world, 0, 0) == origin && origin->generated.load(),
            "benchmark handoff regression reuses the warm origin");
    Config::RENDER_DISTANCE = oldRenderDistance;
}

// 4. Small deterministic streaming benchmark. It deliberately reports
// latency rather than asserting a machine-dependent threshold; CI still
// exercises cold generation, disk cache revisit, warm promotion and the main
// thread frame samples used for p50/p95/p99 diagnostics.
void testStreamingBenchmark() {
    const int oldRenderDistance = Config::RENDER_DISTANCE;
    Config::RENDER_DISTANCE = 0;
    const auto root = std::filesystem::temp_directory_path() /
                      "minecraftc-world-orch-streaming-benchmark";
    std::filesystem::remove_all(root);
    std::filesystem::create_directories(root);
    SaveStore store(root);

    struct Measurement {
        double elapsedMs = 0.0;
        size_t iterations = 0;
        std::vector<double> frames;
    };
    // The legs intentionally report latency instead of asserting a
    // machine-dependent threshold, so give each leg a generous wall-clock
    // budget.  The old fixed 2000-iteration cap (~2s) was tight enough to
    // flake on loaded CI runners even when the pipeline was healthy.
    auto runUntilReady = [](WorldRuntime& world, ThreadPool& pool,
                            const glm::dvec3& position,
                            bool requireCacheHit, const char* leg) {
        Measurement result;
        const auto start = std::chrono::steady_clock::now();
        const auto deadline = start + std::chrono::seconds(60);
        for (; result.iterations < 120000 &&
               std::chrono::steady_clock::now() < deadline; ++result.iterations) {
            const auto frameStart = std::chrono::steady_clock::now();
            world.streaming.update(position, 1);
            world.streaming.enqueueGeneration();
            world.streaming.processCompletedGenerations();
            const bool ready = streamingBenchmarkReady(world, pool, requireCacheHit);
            const auto frameEnd = std::chrono::steady_clock::now();
            result.frames.push_back(std::chrono::duration<double, std::milli>(
                frameEnd - frameStart).count());
            if (ready) break;
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        result.elapsedMs = std::chrono::duration<double, std::milli>(
            std::chrono::steady_clock::now() - start).count();
        const auto progress = world.streaming.generationProgress();
        const bool ready = streamingBenchmarkReady(world, pool, requireCacheHit);
        if (!ready) {
            std::cerr << "[streaming benchmark] " << leg << " leg timed out:"
                      << " total=" << progress.total
                      << " completed=" << progress.completed
                      << " cacheHits=" << progress.cacheHits
                      << " cacheMisses=" << progress.cacheMisses
                      << " poolPending=" << pool.pendingCount()
                      << " poolIdle=" << pool.idle()
                      << " elapsedMs=" << result.elapsedMs << '\n';
        }
        const std::string message =
            std::string(leg) + " streaming benchmark reaches its single-chunk target";
        require(ready, message.c_str());
        return result;
    };
    auto percentile = [](std::vector<double> samples, double fraction) {
        if (samples.empty()) return 0.0;
        std::sort(samples.begin(), samples.end());
        const size_t index = std::min(
            samples.size() - 1,
            static_cast<size_t>(fraction * static_cast<double>(samples.size() - 1)));
        return samples[index];
    };

    Measurement cold;
    {
        ThreadPool pool(2);
        WorldRuntime world;
        world.setThreadPool(&pool);
        world.setSaveStore(&store);
        world.resetForNewSeed(808080);
        cold = runUntilReady(world, pool, {0.5, 64.0, 0.5}, false, "cold");
        world.streaming.persistGeneratedChunks();
    }

    Measurement disk;
    {
        ThreadPool pool(2);
        WorldRuntime world;
        world.setThreadPool(&pool);
        world.setSaveStore(&store);
        world.resetForNewSeed(808080);
        disk = runUntilReady(world, pool, {0.5, 64.0, 0.5}, true, "disk");
    }

    Measurement warm;
    {
        ThreadPool pool(2);
        WorldRuntime world;
        world.setThreadPool(&pool);
        world.resetForNewSeed(909090);
        runUntilReady(world, pool, {0.5, 64.0, 0.5}, false, "warm-setup");
        Chunk* origin = WorldRuntimeFixture::chunk(world, 0, 0);
        world.streaming.update({16.5, 64.0, 0.5}, 1);
        world.streaming.processCompletedGenerations(false);
        require(origin->lifecycle.load() == Chunk::LifecycleState::Warm,
                "benchmark warm leg promotes the origin to warm cache");
        const auto warmStart = std::chrono::steady_clock::now();
        const auto frameStart = warmStart;
        world.streaming.update({0.5, 64.0, 0.5}, 1);
        world.streaming.processCompletedGenerations(false);
        const auto frameEnd = std::chrono::steady_clock::now();
        warm.elapsedMs = std::chrono::duration<double, std::milli>(
            frameEnd - warmStart).count();
        warm.frames.push_back(std::chrono::duration<double, std::milli>(
            frameEnd - frameStart).count());
        require(WorldRuntimeFixture::chunk(world, 0, 0) == origin && origin->generated.load(),
                "benchmark warm leg reuses the origin pointer");
    }

    std::cout << std::fixed << std::setprecision(2)
              << "[streaming benchmark] cold=" << cold.elapsedMs
              << "ms disk=" << disk.elapsedMs
              << "ms warm=" << warm.elapsedMs
              << "ms main(p50/p95/p99)="
              << percentile(cold.frames, .50) << "/"
              << percentile(cold.frames, .95) << "/"
              << percentile(cold.frames, .99) << "ms max="
              << percentile(cold.frames, 1.0) << "ms\n";
    std::filesystem::remove_all(root);
    Config::RENDER_DISTANCE = oldRenderDistance;
}

// 5. Generation handoff: completed generations apply exactly once and the
// chunk set stays fully generated afterwards.
void testGenerationHandoff() {
    ThreadPool pool(2);
    WorldRuntime world;
    world.setThreadPool(&pool);
    world.resetForNewSeed(42);

    loadTarget(world);
    generateTarget(world, pool);

    // Re-applying completed generations is idempotent: no chunk is left
    // half-generated and no second pass changes the progress.
    const auto progressAfter = world.streaming.generationProgress();
    world.streaming.processCompletedGenerations();
    const auto progressAgain = world.streaming.generationProgress();
    require(progressAgain.completed == progressAfter.completed &&
                progressAgain.completed == progressAgain.total,
            "completed generation application is idempotent");

    // Loaded chunks stay resident while the player remains in the target.
    require(isChunkActive(world, 0, 0) && isChunkActive(world, 1, 1),
            "chunks remain resident inside the render target");
    drainWorkers(world, pool);
}

void testBulkLightReplacement() {
    Chunk chunk(2, -3);
    std::vector<uint8_t> light(
        static_cast<size_t>(Config::CHUNK_VOLUME), 0);
    light.front() = 0xa3;
    light.back() = 0x5c;
    const uint64_t revision = chunk.dataRevision();

    chunk.replaceRawLight(light);

    require(chunk.dataRevision() == revision + 1,
            "bulk light replacement did not publish one chunk revision");
    require(chunk.getPackedLight(0, Config::WORLD_MIN_Y, 0) == 0xa3 &&
                chunk.getPackedLight(Config::CHUNK_SIZE_X - 1,
                    Config::WORLD_MAX_Y - 1,
                    Config::CHUNK_SIZE_Z - 1) == 0x5c,
            "bulk light replacement did not preserve packed light values");

    bool rejected = false;
    light.pop_back();
    try {
        chunk.replaceRawLight(light);
    } catch (const std::runtime_error&) {
        rejected = true;
    }
    require(rejected, "bulk light replacement accepted a truncated map");
    require(chunk.dataRevision() == revision + 1,
            "rejected light replacement changed the chunk revision");
}

// A budget cutoff during the final generation handoff must retain the
// untouched completion tail. Dimension loading depends on a later frame being
// able to initialize lighting and make every generated chunk meshable.
void testBudgetedGenerationHandoff() {
    const int oldRenderDistance = Config::RENDER_DISTANCE;
    Config::RENDER_DISTANCE = 2;
    ThreadPool pool(8);
    WorldRuntime world;
    world.setThreadPool(&pool);
    world.resetForNewSeed(4242, WorldType::Normal, DimensionId::Heaven);
    world.streaming.update({0.5, 120.0, 0.5}, Config::LOADING_CHUNK_LOADS_PER_FRAME);

    const auto deadline=std::chrono::steady_clock::now()+std::chrono::seconds(15);
    while(std::chrono::steady_clock::now()<deadline) {
        world.streaming.enqueueGeneration();
        const auto progress = world.streaming.generationProgress();
        if (progress.total > 0 && progress.completed == progress.total &&
            pool.idle())
            break;
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    require(world.streaming.generationProgress().total>0&&world.streaming.generationProgress().completed==world.streaming.generationProgress().total&&pool.idle(),
            "heaven chunks finish before the budgeted handoff test");

    world.streaming.processCompletedGenerations(
        true, std::numeric_limits<double>::min());
    world.streaming.processCompletedGenerations(true, 10000.0);
    const auto handedOff = world.streaming.generationProgress();
    require(handedOff.lightingReady == handedOff.total,
            "budgeted generation handoff lost completion entries");
    drainWorkers(world, pool);
    Config::RENDER_DISTANCE = oldRenderDistance;
}

// 6. Seed reset: a new seed clears the world state, bumps the streaming
// revision, and generates different terrain.
void testSeedReset() {
    ThreadPool pool(2);
    WorldRuntime world;
    world.setThreadPool(&pool);

    world.resetForNewSeed(777);
    loadTarget(world);
    generateTarget(world, pool);
    const uint64_t revisionA = world.streamingRevision();
    std::vector<int> heightsA;
    for (int x = -5; x <= 5; ++x) {
        for (int z = -5; z <= 5; ++z) {
            heightsA.push_back(world.getSurfaceY(x, z));
        }
    }

    world.resetForNewSeed(778);
    require(world.getActiveChunks().empty(), "reset clears active chunks");
    require(world.streamingRevision() != revisionA,
            "reset bumps the streaming revision");
    loadTarget(world);
    generateTarget(world, pool);
    std::vector<int> heightsB;
    for (int x = -5; x <= 5; ++x) {
        for (int z = -5; z <= 5; ++z) {
            heightsB.push_back(world.getSurfaceY(x, z));
        }
    }
    require(heightsA != heightsB, "a different seed changes the terrain");
    drainWorkers(world, pool);
}

// 7. Autosave queue: bounded flushes leave pending saves visible, unbounded
// flushes persist everything.
void testAutosaveQueue() {
    const auto root = std::filesystem::temp_directory_path() /
                      "minecraftc-world-orch-autosave";
    std::filesystem::remove_all(root);
    std::filesystem::create_directories(root);
    {
        SaveStore store(root);
        ThreadPool pool(2);
        WorldRuntime world;
        world.setThreadPool(&pool);
        world.setSaveStore(&store);
        world.resetForNewSeed(2024);

        // Load a small target; the second edit targets a neighboring chunk that
        // does not exist yet and is created on demand.
        int frames = 0;
        do {
            world.streaming.update({0.5, 64.0, 0.5}, 3);
            world.streaming.enqueueGeneration();
            world.streaming.processCompletedGenerations();
            ++frames;
        } while (!world.streaming.streamingTargetReady() && frames < 400);
        require(world.streaming.streamingTargetReady(), "small target streams in");
        generateTarget(world, pool);
        const int surface = world.getSurfaceY(0, 0);
        world.setBlock(0, surface + 1, 0, BlockId::STONE);
        world.setBlock(16, surface + 1, 0, BlockId::COBBLESTONE);

        world.saves.beginModifiedChunkAutosave();
        require(world.saves.hasPendingModifiedChunkSaves(),
                "autosave begin moves edits into the pending queue");
        require(!world.saves.flushModifiedChunks(1),
                "bounded flush leaves pending saves");
        require(world.saves.hasPendingModifiedChunkSaves(),
                "pending saves remain visible after a bounded flush");
        require(world.saves.flushModifiedChunks(), "unbounded flush completes");
        require(!world.hasModifiedChunks(), "all modified state is persisted");
        drainWorkers(world, pool);
    }
    std::filesystem::remove_all(root);
}

// 8. Mesh pipeline: completed meshes upload once, stale revisions are
// skipped, and GPU meshes release/restore through the renderer.
void testMeshPipeline() {
    StubRenderer stub;
    ThreadPool pool(2);
    WorldRuntime world;
    world.setThreadPool(&pool);
    world.resetForNewSeed(555);

    // Load exactly one chunk so mesh counts are deterministic.
    world.streaming.update({0.5, 64.0, 0.5}, 1);
    world.streaming.enqueueGeneration();
    world.streaming.waitForInitialGeneration(8000);
    world.streaming.processCompletedGenerations();
    drainWorkers(world, pool);

    require(world.getActiveChunks().size() == 1,
            "bounded update loads exactly one chunk");

    const int surface = world.getSurfaceY(0, 0);

    // This controlled one-chunk fixture protects resource ownership: one
    // completed mesh has one GPU owner, stale work has none. These counts are
    // deliberate duplicate/leak guards, independent of streaming tuning.
    // First pass: the dirty chunk builds and uploads once.
    world.presentation.enqueueMeshBuilds(4);
    drainWorkers(world, pool);
    world.presentation.processCompletedMeshes(&stub, 4);
    require(stub.uploadCount == 1, "completed mesh uploads exactly once");
    require(stub.lastUploadBytes > 0, "uploaded mesh carries geometry");

    // Second pass: an edit after the worker finished makes the pending mesh
    // stale; the upload is skipped and the chunk is re-dirtied.
    world.setBlock(0, surface + 1, 0, BlockId::STONE);
    world.presentation.enqueueMeshBuilds(4);
    drainWorkers(world, pool);
    world.setBlock(1, surface + 1, 1, BlockId::COBBLESTONE);
    world.presentation.processCompletedMeshes(&stub, 4);
    require(stub.uploadCount == 1, "stale-revision mesh is skipped");

    // Third pass: the rebuilt mesh uploads again.
    world.presentation.enqueueMeshBuilds(4);
    drainWorkers(world, pool);
    world.presentation.processCompletedMeshes(&stub, 4);
    require(stub.uploadCount == 2, "rebuilt mesh uploads after revision change");

    // GPU release and restore round trip through the renderer.
    world.presentation.invalidateGpuMeshes();
    require(stub.releaseCount >= 1, "invalidating meshes releases GPU buffers");
    world.presentation.restoreGpuMeshes();
    require(stub.uploadCount >= 3, "restore re-uploads active meshes");

    // Pure fluid edits are merged for two game ticks, while an ordinary block
    // edit in the same chunk bypasses that window immediately.
    const Chunk* fluidChunk = world.getActiveChunks().front();
    // At surface + 1 the second water source replaces soil and uproots
    // a plant above it. Keep this fixture free of non-fluid mutations.
    const int fluidY = surface + 32;
    const auto solidRevision = fluidChunk->nonFluidRevision();
    world.setBlock(2, fluidY, 2, BlockId::WATER);
    world.ticks.tickFluids(1000, 1);
    world.presentation.enqueueMeshBuilds(4);
    const uint64_t firstFluidAttempt = world.presentation.meshState(*fluidChunk).lastFluidMeshAttemptTick();
    drainWorkers(world, pool);
    world.presentation.processCompletedMeshes(&stub, 4);
    world.setBlock(3, fluidY, 2, BlockId::WATER);
    world.ticks.tickFluids(1001, 0);
    require(fluidChunk->nonFluidRevision()==solidRevision,
            "pure fluid edits leave ordinary mesh revision unchanged");
    world.presentation.enqueueMeshBuilds(4);
    require(world.presentation.meshState(*fluidChunk).lastFluidMeshAttemptTick() == firstFluidAttempt,
            "fluid-only mesh work is merged inside the 100 ms window");
    world.setBlock(3, fluidY, 2, BlockId::STONE);
    world.presentation.enqueueMeshBuilds(4);
    require(world.presentation.meshState(*fluidChunk).lastFluidMeshAttemptTick() == 1001,
            "ordinary block edits bypass the fluid mesh merge window");
    drainWorkers(world, pool);
    world.presentation.processCompletedMeshes(&stub, 4);
    drainWorkers(world, pool);
}

// 6. Fluid ticks: water falls through open air. Lava does not bypass the
// Java fire path by directly igniting adjacent TNT.
void testFluidTicks() {
    ThreadPool pool(2);
    WorldRuntime world;
    world.setThreadPool(&pool);
    world.resetForNewSeed(999);

    world.streaming.update({0.5, 64.0, 0.5}, 1);
    world.streaming.enqueueGeneration();
    world.streaming.waitForInitialGeneration(8000);
    world.streaming.processCompletedGenerations();
    drainWorkers(world, pool);

    // Open sky column: a water source falls one cell per fluid tick window
    // (each fall re-schedules with a +5 tick delay).
    require(world.getBlock(0, 80, 0) == BlockId::AIR,
            "sky column above the terrain is open air");
    world.setBlock(0, 80, 0, BlockId::WATER);
    const FluidTickStats queued = world.ticks.tickFluids(
        1, FluidTickBudget{0});
    require(queued.queueSize == 1,
            "a newly placed source creates one indexed fluid task");
    world.setBlock(0, 80, 0, BlockId::AIR);
    world.setBlock(0, 80, 0, BlockId::WATER);
    const FluidTickStats deduplicated = world.ticks.tickFluids(
        2, FluidTickBudget{0});
    require(deduplicated.queueSize == 1,
            "repeated source rescheduling keeps one heap node");
    world.setBlock(0, 80, 0, BlockId::AIR);
    const FluidTickStats canceled = world.ticks.tickFluids(
        3, FluidTickBudget{0});
    require(canceled.queueSize == 0,
            "removing a fluid cancels its indexed heap node immediately");
    world.setBlock(0, 80, 0, BlockId::WATER);
    const FluidTickBudget expiredBudget{
        Config::FLUID_UPDATES_PER_TICK,
        std::chrono::steady_clock::now() - std::chrono::milliseconds(1)};
    const FluidTickStats expired = world.ticks.tickFluids(8, expiredBudget);
    require(expired.deadlineReached && expired.updated == 0,
            "an expired shared fluid deadline defers due work safely");
    world.ticks.tickFluids(1000);
    require(isWater(world.getBlock(0, 80, 0)), "water source stays in place");
    require(world.getBlock(0, 79, 0) == BlockId::FALLING_WATER,
            "water spreads as a distinct falling state");
    world.ticks.tickFluids(1005);
    require(world.getBlock(0, 78, 0) == BlockId::FALLING_WATER,
            "water keeps falling with amount eight");

    // Java source conversion requires two horizontal sources and a solid
    // (or source-water) support below; the equivalent lava arrangement does
    // not convert.
    world.setBlock(4, 119, 0, BlockId::STONE);
    world.setBlock(4, 120, 0, BlockId::FLOWING_WATER_7);
    world.setBlock(3, 120, 0, BlockId::WATER);
    world.setBlock(5, 120, 0, BlockId::WATER);
    world.ticks.tickFluids(1010);
    require(world.getBlock(4, 120, 0) == BlockId::WATER,
            "two supported water sources regenerate a source block");
    world.setBlock(8, 119, 0, BlockId::STONE);
    world.setBlock(8, 120, 0, BlockId::FLOWING_LAVA_7);
    world.setBlock(7, 120, 0, BlockId::LAVA);
    world.setBlock(9, 120, 0, BlockId::LAVA);
    world.ticks.tickFluids(1040);
    require(world.getBlock(8, 120, 0) != BlockId::LAVA,
            "lava does not regenerate from horizontal sources");

    // Mixing is directional: water above/alongside hardens lava, water below
    // does not, and a downward lava stream turns water into stone.
    world.setBlock(10, 100, 0, BlockId::LAVA);
    world.setBlock(10, 101, 0, BlockId::WATER);
    require(world.getBlock(10, 100, 0) == BlockId::OBSIDIAN,
            "water above a lava source creates obsidian");
    world.setBlock(12, 100, 0, BlockId::FLOWING_LAVA_4);
    world.setBlock(13, 100, 0, BlockId::WATER);
    require(world.getBlock(12, 100, 0) == BlockId::COBBLESTONE,
            "water beside flowing lava creates cobblestone");
    world.setBlock(14, 101, 0, BlockId::LAVA);
    world.setBlock(14, 100, 0, BlockId::WATER);
    require(world.getBlock(14, 101, 0) == BlockId::LAVA,
            "water below lava does not immediately harden it");
    world.setBlock(1, 101, 0, BlockId::LAVA);
    world.setBlock(1, 100, 0, BlockId::WATER);
    world.ticks.tickFluids(1070);
    require(world.getBlock(1, 100, 0) == BlockId::STONE,
            "downward lava flowing into water creates stone");

    // Lava adjacent to TNT is inert until a random lava tick creates FIRE;
    // direct fluid contact must not enqueue an ignition.
    world.setBlock(10, 80, 0, BlockId::TNT);
    world.setBlock(9, 80, 0, BlockId::LAVA);
    world.ticks.tickFluids(1035);
    const auto ignitions = world.effects.takeTntIgnitions();
    require(ignitions.empty(), "lava contact does not bypass the fire system");
    require(world.getBlock(10, 80, 0) == BlockId::TNT,
            "TNT remains until a fire block reaches it");

    // A pending ignition belongs to this world only. Seed reset must clear
    // all WorldSimulation state before the next world starts ticking.
    world.setBlock(12, 80, 0, BlockId::TNT);
    world.setBlock(11, 80, 0, BlockId::LAVA);
    world.resetForNewSeed(1000);
    require(world.effects.takeTntIgnitions().empty(),
            "seed reset clears pending TNT ignitions");
    drainWorkers(world, pool);
}

// 7. Natural generated fluids wake when their chunk is attached, without
// requiring a full-height boundary scan.
void testNaturalFluidLoading() {
    ThreadPool pool(2);
    WorldRuntime world;
    world.setThreadPool(&pool);
    world.resetForNewSeed(1004);

    world.streaming.update({0.5, 64.0, 0.5}, 1);
    world.streaming.enqueueGeneration();
    world.streaming.waitForInitialGeneration(8000);
    Chunk* chunk = WorldRuntimeFixture::chunk(world, 0, 0);
    require(chunk != nullptr && chunk->generated.load(),
            "generated chunk is available before its first apply");

    // Add a terrain-like exposed source to the unpublished generated chunk.
    // It is deliberately on the seam so the same path also covers the
    // boundary wake-up used when its neighboring chunk arrives later.
    const int sourceY = Config::WORLD_MAX_Y - 2;
    chunk->setBlock(0, sourceY - 1, 0, BlockId::STONE);
    chunk->setBlock(0, sourceY, 0, BlockId::WATER);
    chunk->setBlock(1, sourceY, 0, BlockId::AIR);
    chunk->setBlock(0, sourceY, 1, BlockId::AIR);

    world.streaming.processCompletedGenerations();
    drainWorkers(world, pool);
    require(world.ticks.tickFluids(1000, 4096) > 0,
            "natural generated fluid is scheduled on chunk load");
    require(isWater(world.getBlock(1, sourceY, 0)) &&
                world.getBlock(1, sourceY, 0) != BlockId::WATER &&
                isWater(world.getBlock(0, sourceY, 1)) &&
                world.getBlock(0, sourceY, 1) != BlockId::WATER,
            "natural generated source resumes horizontal flow");
    drainWorkers(world, pool);
}

// 8. Superflat fluid spread: a placed source fans out over a supported flat
// surface, and the scheduler enforces its per-tick work budget.
void testSuperflatFluidSpreadAndBudget() {
    ThreadPool pool(2);
    WorldRuntime world;
    world.setThreadPool(&pool);
    world.resetForNewSeed(1002, WorldType::Superflat);

    world.streaming.update({0.5, -60.0, 0.5}, 1);
    world.streaming.enqueueGeneration();
    world.streaming.waitForInitialGeneration(8000);
    world.streaming.processCompletedGenerations();
    drainWorkers(world, pool);

    const int surface = world.getSurfaceY(0, 0);
    require(surface == Config::WORLD_MIN_Y + 3,
            "superflat fluid test has the expected grass surface");
    const glm::ivec3 source{8, surface + 1, 8};
    world.setBlock(source.x, source.y, source.z, BlockId::WATER);
    world.ticks.tickFluids(1000);
    for (const glm::ivec3& offset : FLUID_HORIZONTAL_OFFSETS) {
        const BlockId spread = world.getBlock(
            source.x + offset.x, source.y, source.z + offset.z);
        require(isWater(spread) && spread != BlockId::WATER,
                "superflat water source spreads horizontally");
    }

    // Fill two active chunks with source cells.  There are more due tasks
    // than one tick may inspect, so the second call must still have work left
    // after the first bounded pass.
    world.resetForNewSeed(1003, WorldType::Superflat);
    world.streaming.update({0.5, -60.0, 0.5}, 2);
    world.streaming.enqueueGeneration();
    world.streaming.waitForInitialGeneration(8000);
    world.streaming.processCompletedGenerations();
    drainWorkers(world, pool);
    std::vector<std::pair<int, int>> activeKeys;
    for (const Chunk* chunk : world.getActiveChunks())
        activeKeys.emplace_back(chunk->cx, chunk->cz);
    require(activeKeys.size() == 2,
            "fluid budget test loads two complete superflat chunks");
    for (const auto& [cx, cz] : activeKeys)
        for (int z = 0; z < Config::CHUNK_SIZE_Z; ++z)
            for (int x = 0; x < Config::CHUNK_SIZE_X; ++x)
                world.setBlock(cx * Config::CHUNK_SIZE_X + x,
                               Config::WORLD_MIN_Y + 4,
                               cz * Config::CHUNK_SIZE_Z + z, BlockId::WATER);
    world.ticks.resetFluidLightingStatistics();
    const FluidTickStats first = world.ticks.tickFluids(
        2000, FluidTickBudget{Config::FLUID_UPDATES_PER_TICK});
    const FluidTickStats second = world.ticks.tickFluids(
        2000, FluidTickBudget{Config::FLUID_UPDATES_PER_TICK});
    require(first.updated == Config::FLUID_UPDATES_PER_TICK &&
                second.updated == Config::FLUID_UPDATES_PER_TICK,
            "fluid scheduler preserves queued work across bounded ticks");
    const auto lighting = world.ticks.fluidLightingStatistics();
    require(lighting.columnScans <= first.changed + second.changed,
            "fluid batch lighting scans each changed column at most once per batch");
    std::cout << "[fluid benchmark] examined=" << first.examined + second.examined
              << " changed=" << first.changed + second.changed
              << " queue=" << second.queueSize
              << " light-columns=" << lighting.columnScans << "\n";
    drainWorkers(world, pool);
}

// 9. Beds are an atomic two-cell world structure. Invalid legacy halves stay
// removable but never become valid respawn anchors.
void testBedLifecycle() {
    ThreadPool pool(2);
    WorldRuntime world;
    world.setThreadPool(&pool);
    world.resetForNewSeed(314159);
    world.streaming.update({0.5, 64.0, 0.5}, 1);
    world.streaming.enqueueGeneration();
    world.streaming.waitForInitialGeneration(8000);
    world.streaming.processCompletedGenerations();
    drainWorkers(world, pool);

    const glm::ivec3 foot{0, 300, 0};
    const glm::ivec3 head{1, 300, 0};
    world.setBlock(foot.x, foot.y, foot.z, BlockId::AIR);
    world.setBlock(head.x, head.y, head.z, BlockId::AIR);
    world.setBlock(foot.x, foot.y - 1, foot.z, BlockId::STONE);
    world.setBlock(head.x, head.y - 1, head.z, BlockId::STONE);
    require(world.placeBed(foot, BedDirection::East),
            "supported empty cells rejected a directional bed");
    const auto canonicalFoot = world.validBedFoot(head);
    require(world.getBlock(foot.x, foot.y, foot.z) ==
                BlockId::WHITE_BED_FOOT_EAST &&
            world.getBlock(head.x, head.y, head.z) ==
                BlockId::WHITE_BED_HEAD_EAST &&
            canonicalFoot && *canonicalFoot == foot,
            "placed bed halves are not reciprocal or canonicalized to the foot");
    require(!world.raycast({-0.5, 300.8, 0.5}, {1.0f, 0.0f, 0.0f}, 3.0f),
            "raycast hit the invisible upper portion of a low bed");
    require(world.raycast(
                {-0.5, 300.3, 0.5}, {1.0f, 0.0f, 0.0f}, 3.0f).has_value(),
            "raycast missed the visible bed body");

    world.setBlock(head.x, head.y, head.z, BlockId::AIR);
    require(world.getBlock(foot.x, foot.y, foot.z) == BlockId::AIR &&
            world.getBlock(head.x, head.y, head.z) == BlockId::AIR,
            "removing the head did not atomically remove the foot");

    world.setBlock(foot.x, foot.y, foot.z, BlockId::COBBLESTONE_SLAB_BOTTOM);
    const auto slabHit = world.raycast(
        {0.5, 302.0, 0.5}, {0.0f, -1.0f, 0.0f}, 4.0f);
    require(slabHit && slabHit->faceNormal == glm::ivec3(0, 1, 0) &&
                std::abs(slabHit->hitPosition.y - 300.5) < 0.0001 &&
                std::abs(slabHit->distance - 1.5) < 0.0001,
            "partial-shape raycast returned the voxel boundary instead of slab surface");
    world.setBlock(foot.x, foot.y, foot.z, BlockId::AIR);

    world.setBlock(head.x, head.y, head.z, BlockId::COBBLESTONE);
    require(!world.placeBed(foot, BedDirection::East) &&
            world.getBlock(foot.x, foot.y, foot.z) == BlockId::AIR,
            "occupied head space allowed a partial bed placement");
    world.setBlock(head.x, head.y, head.z, BlockId::AIR);

    world.setBlock(foot.x, foot.y, foot.z, BlockId::WHITE_BED);
    require(!world.validBedFoot(foot),
            "an orphaned legacy white bed became a valid respawn anchor");
    world.setBlock(foot.x, foot.y, foot.z, BlockId::AIR);
    require(world.getBlock(foot.x, foot.y, foot.z) == BlockId::AIR,
            "orphaned legacy bed could not be removed");
    drainWorkers(world, pool);
}

void testGeneratedBlockEntityRegistration() {
    // World-generated Chest/Furnace blocks register runtime block entities
    // without entering the player-override map, so structure work blocks
    // stay interactive after streaming generation.
    ChunkStore store;
    WorldPersistence persistence(store);
    Chunk* chunk = store.get(3, -2);
    chunk->generated = true;
    const int y = 70;
    const auto localIndex = [](int x, int z, int worldY) {
        return static_cast<uint32_t>(
            x + z * Config::CHUNK_SIZE_X +
            Config::worldYToStorageY(worldY) * Config::CHUNK_SIZE_X *
                Config::CHUNK_SIZE_Z);
    };
    const uint32_t chestIndex = localIndex(5, 7, y);
    const uint32_t furnaceIndex = localIndex(6, 7, y);
    const uint32_t stoneIndex = localIndex(7, 7, y);
    const uint32_t lootIndex = localIndex(8, 7, y);
    RegionGenerationData::PendingBlock lootMetadata{};
    lootMetadata.lootKey="official_heaven:spire_loot";
    lootMetadata.structureKey="official_heaven:spire";
    lootMetadata.lootRevision=Plugins::content().extensions.loot.at(lootMetadata.lootKey).revision;
    store.withUnique([&](ChunkStore&) {
        persistence.registerGeneratedBlockEntityUnlocked(
            3, -2, chestIndex, BlockId::CHEST);
        persistence.registerGeneratedBlockEntityUnlocked(
            3, -2, furnaceIndex, BlockId::FURNACE);
        // Re-registration keeps the original entity instead of retyping it.
        persistence.registerGeneratedBlockEntityUnlocked(
            3, -2, chestIndex, BlockId::FURNACE);
        // Non-work blocks never register an entity.
        persistence.registerGeneratedBlockEntityUnlocked(
            3, -2, stoneIndex, BlockId::STONE);
        persistence.registerGeneratedBlockEntityUnlocked(
            3, -2, lootIndex, BlockId::CHEST,
            StructureLootProfile::None, 0x12345678u, &lootMetadata);
    });
    const BlockEntity* chestEntity = persistence.getBlockEntity(
        {3 * 16 + 5, y, -2 * 16 + 7});
    const BlockEntity* furnaceEntity = persistence.getBlockEntity(
        {3 * 16 + 6, y, -2 * 16 + 7});
    require(chestEntity && chestEntity->type == BlockEntityType::Chest,
            "generated chest did not register a chest block entity");
    require(furnaceEntity && furnaceEntity->type == BlockEntityType::Furnace,
            "generated furnace did not register a furnace block entity");
    require(persistence.getBlockEntity({3 * 16 + 7, y, -2 * 16 + 7}) == nullptr,
            "non-work block registered a block entity");
    const glm::ivec3 lootPosition{3 * 16 + 8, y, -2 * 16 + 7};
    const BlockEntity* lootEntity=persistence.getBlockEntity(lootPosition);
    require(lootEntity&&lootEntity->lootKey==lootMetadata.lootKey&&std::any_of(lootEntity->chest.begin(),lootEntity->chest.end(),
                [](const ItemStack& stack){return !stack.empty();}),
            "generated structure chest did not receive deterministic loot");
    const auto originalLoot=lootEntity->chest;
    store.withUnique([&](ChunkStore&) {
        persistence.registerGeneratedBlockEntityUnlocked(
            3,-2,lootIndex,BlockId::CHEST,
            StructureLootProfile::Village,0xDEADBEEFu);
    });
    const auto& repeatedLoot=persistence.getBlockEntity(lootPosition)->chest;
    bool lootUnchanged=true;
    for(size_t i=0;i<repeatedLoot.size();++i)
        lootUnchanged=lootUnchanged&&repeatedLoot[i].id==originalLoot[i].id&&
            repeatedLoot[i].count==originalLoot[i].count&&
            repeatedLoot[i].damage==originalLoot[i].damage;
    require(lootUnchanged,
            "re-registering a generated chest refreshed its saved loot");

    // A player edit removing the chest also removes its entity.
    persistence.recordOverride(3, -2, chestIndex, BlockId::AIR);
    require(persistence.getBlockEntity({3 * 16 + 5, y, -2 * 16 + 7}) == nullptr,
            "removing a generated chest left its block entity behind");
}

void testNewStructureLootPersistence() {
    const auto root = std::filesystem::temp_directory_path() / "minecraftc-world-orch-v18-loot";
    std::filesystem::remove_all(root);
    std::filesystem::create_directories(root);
    SaveStore save(root);
    const auto sameContents = [](const auto& a, const auto& b) {
        return std::equal(a.begin(),a.end(),b.begin(),[](const ItemStack& x,const ItemStack& y) {
            return x.id==y.id && x.count==y.count && x.damage==y.damage;
        });
    };
    for (const auto& fixture : NEW_STRUCTURE_FIXTURES) {
        ChunkStore chunks;
        WorldPersistence persistence(chunks);
        persistence.setSaveStore(&save);
        const auto profile = structureLootProfile(fixture.type);
        const auto baseProfile = fixture.type==StructureType::SwampHut ? StructureLootProfile::TravelerHut :
            fixture.type==StructureType::AbandonedFarmstead ? StructureLootProfile::Village : StructureLootProfile::RuinedTower;
        const int y = 70+static_cast<int>(fixture.type);
        const auto index = [&](int x) { return static_cast<uint32_t>(x+7*16+Config::worldYToStorageY(y)*256); };
        const glm::ivec3 left{-17,y,23}, right{-15,y,23}, baseline{-14,y,23};
        std::array<ItemStack,27> first{};
        for (uint64_t seed = 1; seed <= 32; ++seed) {
            persistence.clear();
            chunks.withUnique([&](ChunkStore&) {
                persistence.registerGeneratedBlockEntityUnlocked(-2,1,index(15),BlockId::CHEST,profile,seed);
                persistence.registerGeneratedBlockEntityUnlocked(-1,1,index(1),BlockId::CHEST,profile,seed);
                persistence.registerGeneratedBlockEntityUnlocked(-1,1,index(2),BlockId::CHEST,baseProfile,seed);
            });
            first = persistence.getBlockEntity(left)->chest;
            require(sameContents(first,persistence.getBlockEntity(right)->chest),
                    "new structure loot changes with chunk or registration order");
            require(sameContents(first,persistence.getBlockEntity(baseline)->chest),
                    "new structure loot no longer reuses its intended supplies");
        }
        // Drain the generated supplies, persist both sides of a negative
        // chunk boundary, then regenerate and apply the saved empty inventory.
        persistence.getBlockEntity(left)->chest.fill({});
        persistence.getBlockEntity(right)->chest.fill({});
        chunks.withUnique([&](ChunkStore&) {
            persistence.saveBlockEntities(-2,1);
            persistence.saveBlockEntities(-1,1);
        });
        persistence.clear();
        chunks.withUnique([&](ChunkStore&) {
            persistence.registerGeneratedBlockEntityUnlocked(-1,1,index(1),BlockId::CHEST,profile,999);
            persistence.registerGeneratedBlockEntityUnlocked(-2,1,index(15),BlockId::CHEST,profile,999);
            persistence.loadBlockEntities(-2,1);
            persistence.loadBlockEntities(-1,1);
            persistence.registerGeneratedBlockEntityUnlocked(-2,1,index(15),BlockId::CHEST,profile,1000);
        });
        for (const auto& position : {left,right}) {
            const auto& contents = persistence.getBlockEntity(position)->chest;
            require(std::all_of(contents.begin(),contents.end(),[](const ItemStack& s) { return s.empty(); }),
                    "new structure chest replenished after save/reload");
        }
    }
    std::filesystem::remove_all(root);
}

void testGeneratedStructureWorkBlocks() {
    // Seed 8 places an abandoned camp (with a generated chest) near world
    // origin. After streaming generation, every generated Chest/Furnace in
    // the loaded area must carry a runtime block entity so right-clicking
    // opens the container instead of being ignored.
    const auto root = std::filesystem::temp_directory_path() /
                      "minecraftc-world-orch-structure-entities";
    std::filesystem::remove_all(root);
    std::filesystem::create_directories(root);
    {
        SaveStore store(root);
        ThreadPool pool(2);
        WorldRuntime world;
        world.setThreadPool(&pool);
        world.setSaveStore(&store);
        world.resetForNewSeed(8);

        loadTarget(world);
        generateTarget(world, pool);

        size_t chests = 0;
        size_t missingEntities = 0;
        for (const Chunk* chunk : world.getActiveChunks()) {
            if (chunk == nullptr || !chunk->generated.load()) continue;
            std::vector<uint16_t> blocks(chunk->rawBlocks(),
                                        chunk->rawBlocks() + Config::CHUNK_VOLUME);
            for (int z = 0; z < Config::CHUNK_SIZE_Z; ++z) {
                for (int x = 0; x < Config::CHUNK_SIZE_X; ++x) {
                    const int top = chunk->getColumnMaxY(x, z);
                    for (int y = std::max(Config::WORLD_MIN_Y, top - 16);
                         y <= top; ++y) {
                        const size_t index = static_cast<size_t>(x) +
                            static_cast<size_t>(z) * Config::CHUNK_SIZE_X +
                            static_cast<size_t>(Config::worldYToStorageY(y)) *
                                Config::CHUNK_SIZE_X * Config::CHUNK_SIZE_Z;
                        const BlockId id = static_cast<BlockId>(blocks[index]);
                        if (id != BlockId::CHEST && id != BlockId::FURNACE)
                            continue;
                        if (id == BlockId::CHEST) ++chests;
                        const glm::ivec3 position{
                            chunk->worldX() + x, y, chunk->worldZ() + z};
                        if (world.getBlockEntity(position) == nullptr)
                            ++missingEntities;
                    }
                }
            }
        }
        require(chests > 0,
                "seed 8 generated no chest-bearing structure near spawn");
        require(missingEntities == 0,
                "generated structure work block is missing its block entity");
        drainWorkers(world, pool);
    }
    std::filesystem::remove_all(root);
}

void testHeavenStarstepResolution() {
    const int oldRenderDistance = Config::RENDER_DISTANCE;
    Config::RENDER_DISTANCE = 2;
    ThreadPool pool(2);
    WorldRuntime world;
    world.setThreadPool(&pool);
    world.resetForNewSeed(0x123456789ULL, WorldType::Normal,
                          DimensionId::Heaven);
    loadTarget(world);
    generateTarget(world, pool);

    for (int x = 1; x <= 6; ++x)
        for (int y = 188; y <= 198; ++y)
            world.setBlock(x, y, 0, BlockId::AIR);
    for (int y = 188; y <= 192; ++y)
        world.setBlock(5, y, 0, BlockId::CLOUDSTONE);
    const auto destination = world.starstepDestination(
        {0.5, 190.5, 0.5}, {1.0f, 0.0f, 0.0f});
    require(destination && std::abs(destination->x - 5.5) < 0.001 &&
                std::abs(destination->y - 193.01) < 0.001,
            "starstep did not resolve the visible column's safe top");

    for (int y = 188; y <= 191; ++y)
        world.setBlock(2, y, 0, BlockId::SUNSTONE);
    const auto blocked = world.starstepDestination(
        {0.5, 190.5, 0.5}, {1.0f, 0.0f, 0.0f});
    require(blocked && std::abs(blocked->x - 2.5) < 0.001,
            "starstep passed through the first solid obstruction");
    drainWorkers(world, pool);
    Config::RENDER_DISTANCE = oldRenderDistance;

    WorldRuntime overworld;
    require(!overworld.starstepDestination(
                {0.5, 80.0, 0.5}, {1.0f, 0.0f, 0.0f}),
            "starstep remained active outside Heaven");
}

}  // namespace

#include "WorldDoorScenarios.h"
#include "RedstoneTickScenarios.h"

void testSimulationFrontier() {
    const int previousDistance = Config::RENDER_DISTANCE;
    Config::RENDER_DISTANCE = 1;
    WorldRuntime world;
    const glm::dvec3 still(0);
    world.streaming.update({-8, 64, -8}, 32, still, 2);
    require(world.chunkState(2, -1) == World::QueryState::Unloaded,
            "initial spawn does not infer a movement direction");
    world.streaming.update({-7, 64, -8}, 1, still, 2);
    int allocated = 0;
    for (int z = -2; z <= 2; ++z)
        for (int x = -2; x <= 2; ++x)
            if (x*x + z*z <= 4 && (x+1)*(x+1) + z*z > 4 &&
                world.chunkState(x, z-1) != World::QueryState::Unloaded) ++allocated;
    require(allocated == 1, "predicted frontier respects the shared allocation budget");
    world.streaming.update({-7, 64, -8}, 32, still, 2);
    for (int z = -2; z <= 2; ++z)
        for (int x = -2; x <= 2; ++x)
            if (x*x + z*z <= 4)
                require(world.chunkState(x, z-1) == World::QueryState::Loading,
                        "movement without velocity prepares the complete next simulation ring");
    require(world.getSimulationChunks().size() == 13 && world.getActiveChunks().size() == 5 &&
            world.streaming.generationProgress().total == 5, "prediction cannot enlarge active circles");
    world.streaming.update({0, 64, -8}, 1, still, 2);
    require(world.getSimulationChunks().size() == 13 && world.getActiveChunks().size() == 5,
            "crossing promotes the ring without rendering simulation-only chunks");
    world.streaming.update({0, 64, -8}, 32, {-1, 0, -1}, 2);
    require(world.chunkState(-3,-2) == World::QueryState::Loading &&
            world.chunkState(0,-4) == World::QueryState::Loading,
            "turning in place prepares diagonal and intermediate axis crossings");
    Config::RENDER_DISTANCE = previousDistance;
}

void testGuestStreamingInterests() {
    const int previousDistance = Config::RENDER_DISTANCE;
    Config::RENDER_DISTANCE = 2;
    WorldRuntime world;
    world.streaming.setAdditionalStreamingInterests({{-100, -100, 2}, {100, 100, 2}});
    world.streaming.update({.5, 64, .5}, 3);
    require(world.getSimulationChunks().size() == 3, "guest streaming exceeded shared load budget");
    const auto contains = [&](int cx, int cz) {
        for (const auto* chunk : world.getSimulationChunks())
            if (chunk->cx == cx && chunk->cz == cz) return true;
        return false;
    };
    require(contains(0, 0) && contains(-100, -100) && contains(100, 100),
            "guest near chunks were starved by host render radius");
    require(!world.streaming.streamingTargetReady(), "guest allocations prematurely completed local loading");
    for (auto* chunk : world.getSimulationChunks())
        if (chunk->cx != 0 || chunk->cz != 0) WorldRuntimeFixture::chunk(world, chunk->cx, chunk->cz)->generated = true;
    require(world.streaming.generationProgress().completed == 0,
            "guest generation inflated local loading progress");
    for (int i = 0; i < 20; ++i) world.streaming.update({.5, 64, .5}, 3);
    const auto targetWithGuests=world.streaming.generationProgress().total;
    world.streaming.setAdditionalStreamingInterests({});
    for (int i = 0; i < 20; ++i) world.streaming.update({.5, 64, .5}, 3);
    require(targetWithGuests>0&&world.streaming.generationProgress().total==targetWithGuests,
            "guest interests changed local rendering/loading target");
    require(!contains(-100, -100) && !contains(100, 100),
            "departed guest chunks were retained indefinitely");
    bool rejected = false;
    try { world.streaming.setAdditionalStreamingInterests({{0, 0, 17}}); }
    catch (const std::invalid_argument&) { rejected = true; }
    require(rejected, "invalid guest render radius accepted");
    Config::RENDER_DISTANCE = previousDistance;
}

int main(int argc,char** argv) try {
    installHeavenFixture();
    if(argc==2 && std::string(argv[1])=="--benchmark-handoff-test") {
        testBenchmarkGenerationHandoff();return 0;
    }
    if(argc==3 && std::string(argv[1])=="--redstone-budget-tests") {
        RedstoneTickScenarios::run(argv[2]);return 0;
    }
    if(argc==2 && std::string(argv[1])=="--redstone-tests") {
        try {testRedstoneCircuits();std::cout<<"Redstone world circuits passed\n";return 0;}
        catch(const std::exception& error){std::cerr<<"Redstone world circuits failed: "<<error.what()<<'\n';return 1;}
    }
    testAdaptiveGenerationBudget();
    testSimulationFrontier();
    testGuestStreamingInterests();
    testDoorsAndButtons();
    testRedstoneCircuits();
    testChunkStreaming();
    testAsyncGeneratedCacheRoundTrip();
    testWarmChunkBacktrack();
    testBudgetedWarmChunkRetirement();
    testRetirementSlice();
    testParkedTimerRetirement();
    testBenchmarkGenerationHandoff();
    testStreamingBenchmark();
    testGenerationHandoff();
    testBulkLightReplacement();
    testBudgetedGenerationHandoff();
    testSeedReset();
    testAutosaveQueue();
    testMeshPipeline();
    testFluidTicks();
    testNaturalFluidLoading();
    testSuperflatFluidSpreadAndBudget();
    testBedLifecycle();
    testGeneratedBlockEntityRegistration();
    testNewStructureLootPersistence();
    testGeneratedStructureWorkBlocks();
    testHeavenStarstepResolution();
    std::cout << "World orchestration tests passed\n";
    return 0;
} catch (...) {
    return TestSupport::reportUnhandledException(__FILE__);
}
