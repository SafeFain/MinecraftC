#pragma once

#include "app/DimensionManager.h"
#include "app/HostLodScheduler.h"
#include "app/InventoryController.h"
#include "app/SessionPersistence.h"
#include "app/GuestRegistry.h"
#include "game/EntityTransferJournal.h"
#include "game/WorldCatalog.h"
#include "app/HostReplication.h"
#include "app/WorldEffectProcessor.h"
#include "world/RedstoneBlocks.h"

namespace SessionHostTests {
inline void registryAndReplication() {
    TestSupport::TemporaryDirectory root;
    DimensionSimulation runtime;
    GuestRegistry registry;
    registry.open(root.path() / "players");
    const auto admit = [&](uint64_t peer, const Lan::Identity& identity) -> LanPlayerRuntime& {
        auto profile = registry.load(identity, GameMode::Survival, {-1, 63, 0});
        auto guest = std::make_unique<LanPlayerRuntime>(runtime.world, runtime.entities, std::move(profile));
        return registry.admit(peer, std::move(guest), Difficulty::Normal);
    };
    const auto first = Lan::ProfileStore::localIdentity(root.path() / "first");
    const auto second = Lan::ProfileStore::localIdentity(root.path() / "second");
    auto& later = admit(7, first);
    auto& earlier = admit(2, second);
    const auto roster = registry.roster("Host", DimensionId::Overworld);
    require(roster.size() == 3 && roster[0].id == 0 && roster[1].id == 2 && roster[2].id == 7 &&
            registry.nextAfter(2) == 7 && registry.nextAfter(7) == 2 &&
            registry.firstIn(DimensionId::Overworld) == &earlier, "guest ordering or wrap changed");
    bool rejected = false;
    try { admit(2, first); } catch (const std::logic_error&) { rejected = true; }
    require(rejected && registry.find(2) == &earlier && registry.size() == 2, "duplicate peer replaced a live player");
    earlier.sleep = 1;
    earlier.bed = {1, 2, 3};
    require(registry.bedOccupied(DimensionId::Overworld, earlier.bed) &&
            !registry.bedOccupied(DimensionId::Nether, earlier.bed), "bed occupancy crossed dimensions");

    const auto request = [&](DimensionId dimension, uint64_t epoch, int x, int z) {
        Lan::Writer writer;
        writer.u8(1);
        Lan::writeDimension(writer, dimension);
        writer.u64(epoch);
        writer.u32(static_cast<uint32_t>(x));
        writer.u32(static_cast<uint32_t>(z));
        HostReplication::requestChunk(later, writer.bytes);
    };
    later.sentChunkRevisions = {{{-1, 0}, 10}, {{1, 2}, 5}};
    request(DimensionId::Nether, 1, -1, 0);
    request(DimensionId::Overworld, 2, -1, 0);
    request(DimensionId::Overworld, 1, 1, 2);
    require(later.sentChunkRevisions.size() == 2, "out-of-range, wrong dimension or stale recovery accepted");
    request(DimensionId::Overworld, 1, -1, 0);
    require(later.sentChunkRevisions.size() == 1 && later.sentChunkRevisions.contains({1, 2}),
            "recovery invalidated the wrong chunk");
    later.lastStateSent = 42;
    HostReplication::beginTravel(later);
    require(later.chunkEpoch == 2 && later.sentChunkRevisions.empty() && later.lastStateSent < 0,
            "travel kept obsolete replication state");

    later.player.setPosition({-10.5, 64, 22});
    registry.save(later, runtime, {});
    registry.remove(7);
    require(!registry.find(7) && registry.nextAfter(2) == 2, "removed player still visible");
    auto& rejoined = admit(7, first);
    require(rejoined.player.getPosition() == glm::dvec3(-10.5, 64, 22) && rejoined.chunkEpoch == 1,
            "rejoin should restore the durable position with a fresh stream");
    registry.clear();
    require(!registry.size() && !registry.accepts(first) && !registry.nextAfter(0), "room teardown leaked guests");
}

inline void effects(bool saving) {
    DimensionSimulation runtime;
    auto& world = runtime.world;
    world.resetForNewSeed(1001, WorldType::Superflat);
    auto* chunk = world.getChunk(0, 0);
    chunk->generated = true;
    chunk->lifecycle = Chunk::LifecycleState::Renderable;
    // Redstone drives consumers only in the active simulation footprint.
    world.update({8.5, 211, 8.5}, 1, glm::dvec3(0), 0);
    world.setBlock(3, 210, 3, BlockId::STONE);
    require(world.placePlayerBlock({3, 211, 3}, BlockId::TORCH), "support fixture failed");
    world.setBlock(3, 210, 3, BlockId::AIR);
    Redstone::State power;
    power.kind = Redstone::Kind::Block;
    power.power = 15;
    world.setBlock(8, 210, 8, BlockId::TNT);
    world.setBlock(9, 210, 8, Redstone::block(power));
    require(world.tickInteractiveBlocks([](const auto&) { return false; }, {}) &&
            world.getBlock(8, 210, 8) == BlockId::AIR, "redstone fixture did not ignite TNT");
    const auto& entities = runtime.entities.entities();
    if (saving) WorldEffectProcessor::drainForSave(runtime, {});
    else {
        WorldEffectProcessor::reactions(runtime, {});
        require(entities.size() == 1, "ignition must wait for the environment phase");
        WorldEffectProcessor::ignitions(runtime);
    }
    require(entities.size() == 2 && entities[0].type == EntityType::Item && entities[0].item.id == ItemId::TORCH &&
            entities[1].type == EntityType::PrimedTnt && entities[1].projectileDamage == 4.f,
            "tick and save must produce the same drop and primed TNT");
    WorldEffectProcessor::drainForSave(runtime, {});
    require(entities.size() == 2, "save replayed consumed world effects");
}

inline void lodScheduling() {
    TestSupport::TemporaryDirectory root;
    SaveStore store(root.path());
    WorldMetadata metadata;
    ThreadPool workers(1);
    DimensionManager dimensions(workers);
    auto& runtime = dimensions.at(DimensionId::Overworld);
    GuestRegistry guests;
    guests.open(root.path() / "players");
    Lan::Host host;
    HostLodScheduler scheduler;
    const auto poll = [&] { scheduler.poll(guests, host, workers, dimensions, &store, metadata); };
    Lan::LodUpdate update;
    update.key = {-1, 0, 1};
    for (uint64_t id = 1; id <= 3; ++id) {
        const auto identity = Lan::ProfileStore::localIdentity(root.path() / std::to_string(id));
        auto profile = guests.load(identity, GameMode::Survival, {});
        auto actor = std::make_unique<LanPlayerRuntime>(runtime.world, runtime.entities, std::move(profile));
        auto& guest = guests.admit(id, std::move(actor), Difficulty::Normal);
        guest.player.setPosition({-1, 64, 0});
        guest.lodRadius = 16;
        auto invalid = update;
        invalid.epoch++;
        HostLodScheduler::request(guest, invalid);
        invalid = update;
        invalid.key.x = 100;
        HostLodScheduler::request(guest, invalid);
        require(!guest.lodSubscriptions.claimNext([](auto) { return 0.; }), "invalid LOD request accepted");
        HostLodScheduler::request(guest, update);
    }
    poll();
    require(scheduler.pending() == 2, "host exceeded or underused the global LOD budget");
    workers.waitIdle();
    auto cancel = update;
    cancel.revision = Lan::CANCEL_LOD_SUBSCRIPTION;
    HostLodScheduler::request(*guests.find(1), cancel);
    HostReplication::beginTravel(*guests.find(2));
    poll();
    require(scheduler.pending() == 1, "cancelled or old epoch was scheduled again");
    require(!guests.find(3)->lodSubscriptions.claimNext([](auto) { return 0.; }),
            "third participant starved after the first batch");
    scheduler.clear();
    workers.waitIdle();
    require(!scheduler.pending(), "room closure kept LOD jobs");
}

inline void checkpointAndWindows() {
    TestSupport::TemporaryDirectory root;
    WorldCatalog catalog(root.path());
    const auto id = catalog.create("component", 92, GameMode::Survival, Difficulty::Normal);
    SessionPersistence saves;
    ThreadPool workers(1);
    DimensionManager dimensions(workers);
    require(!saves.canCheckpoint() && !dimensions.find(2), "idle world already attached");
    saves.open(catalog.open(id));
    const auto prepare = [&](DimensionId target) -> DimensionSimulation& {
        return saves.prepare(dimensions, target);
    };
    auto& primary = prepare(DimensionId::Overworld);
    auto& nether = prepare(DimensionId::Nether);
    primary.ticks = 41;
    nether.ticks = 17;
    require(&prepare(DimensionId::Nether) == &nether && nether.ticks == 17 && nether.store &&
            !dimensions.find(1), "lazy dimension creation replaced a live world or filled a gap");
    Player actor(nether.world);
    actor.setEntityManager(&nether.entities);
    actor.configureRules(GameMode::Survival, Difficulty::Normal);
    actor.setPosition({-8.5, 70, 3.5});
    actor.inventory().slot(0) = {ItemId::DIAMOND, 3, 0};
    InventoryController window;
    require(window.open(actor, nether, InventoryWindowKind::Player), "open player window");
    InventoryAction click;
    click.sequence = 1;
    click.revision = window.snapshot(actor, nether).revision;
    require(window.apply(actor, nether, click) && window.cursor().count == 3, "pickup failed");
    click.sequence++;
    require(!window.apply(actor, nether, click) && actor.inventory().slot(0).empty(),
            "obsolete inventory revision replayed");
    GuestRegistry guests;
    const SessionPersistence::Snapshot snapshot{DimensionId::Nether, dimensions, actor, window, {}, {1., 2.f, 3.f}};
    saves.capture(snapshot, [](DimensionId) { return std::vector<EntityPlayerView>{}; }, workers, guests);
    require(saves.pending(), "checkpoint was not detached");
    window.close(actor, nether);
    require(actor.inventory().count(ItemId::DIAMOND) == 3 && window.cursor().empty(), "close lost held items");
    saves.finish();
    const auto saved = catalog.open(id).loadMetadata();
    require(saved.activeDimension == DimensionId::Nether && saved.worldTicks == 41 &&
            saved.dimensions.at(2).worldTicks == 17 && saved.hostSimulation.portalCooldown == 2.f &&
            saved.heldItems[0].count == 3 && saved.inventory.slot(0).empty(), "live edits leaked into checkpoint");
    std::filesystem::create_directory(EntityTransferJournal::pending(saves.directory()));
    require(saves.transferPending() && !saves.canCheckpoint(), "transfer journal did not block new saves");
    saves.detach(dimensions, actor);
    require(!saves.attached() && !dimensions.find(2) && !primary.initialized,
            "detached dimension retained a store or live simulation");
}

inline int run() {
    lodScheduling();
    checkpointAndWindows();
    registryAndReplication();
    effects(false);
    effects(true);
    return 0;
}
}
