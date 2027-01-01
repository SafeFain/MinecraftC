#pragma once

#include "app/DimensionManager.h"
#include "app/LanChatService.h"
#include "app/CommandExecutor.h"
#include "app/SessionPresentation.h"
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
    auto* chunk = WorldRuntimeFixture::chunk(world, 0, 0);
    chunk->generated = true;
    chunk->lifecycle = Chunk::LifecycleState::Renderable;
    // Redstone drives consumers only in the active simulation footprint.
    world.streaming.update({8.5, 211, 8.5}, 1, glm::dvec3(0), 0);
    world.setBlock(3, 210, 3, BlockId::STONE);
    require(world.placePlayerBlock({3, 211, 3}, BlockId::TORCH), "support fixture failed");
    world.setBlock(3, 210, 3, BlockId::AIR);
    Redstone::State power;
    power.kind = Redstone::Kind::Block;
    power.power = 15;
    world.setBlock(8, 210, 8, BlockId::TNT);
    world.setBlock(9, 210, 8, Redstone::block(power));
    require(world.ticks.tickInteractiveBlocks([](const auto&) { return false; }, {}) &&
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

inline void chatAndCommands() {
    DimensionSimulation runtime;
    GuestRegistry guests;
    TestSupport::TemporaryDirectory root;
    guests.open(root.path() / "players");
    auto identity = Lan::ProfileStore::localIdentity(root.path() / "guest");
    identity.nickname = "Guest";
    auto profile = guests.load(identity, GameMode::Survival, {0, 64, 0});
    auto& guest = guests.admit(1, std::make_unique<LanPlayerRuntime>(
        runtime.world, runtime.entities, std::move(profile)), Difficulty::Normal);
    Lan::Host host;
    Lan::Client client;
    LanChatService chat(host, client, guests);
    for (const auto& message : {Lan::ChatMessage{Lan::ChatKind::Joined, {}, {}},
                                Lan::ChatMessage{Lan::ChatKind::Message, "Host", "hello"}}) {
        bool rejected = false;
        try { chat.receiveGuest(guest, Lan::encodeChat(message), 1.); }
        catch (const Lan::ProtocolError&) { rejected = true; }
        require(rejected, "guest was allowed to forge chat identity or membership");
    }
    const auto payload = Lan::encodeChat({Lan::ChatKind::Message, {}, "hello"});
    for (int i = 0; i < 4; ++i) chat.receiveGuest(guest, payload, 1.);
    require(guest.chatLimit.consume(1.), "invalid messages spent the guest command budget");
    chat.receiveGuest(guest, payload, 1.5);
    const auto messages = chat.take();
    require(messages.size() == 4 && messages.front().nickname == "Guest" && chat.take().empty(),
            "guest chat bypassed the shared command limit or lost its identity");
    chat.receiveGuest(guest, payload, 2.);
    require(chat.take().size() == 1, "fractional chat refill was lost");
    require(!chat.send("bad\nline", 2., "Host", false), "invalid chat accepted");
    for (int i = 0; i < 5; ++i) require(chat.send("ok", 2., "Host", false), "local budget lost");
    require(!chat.send("overflow", 2., "Host", false), "local chat limit ignored");
    chat.reset();
    require(chat.take().empty() && chat.send("new", 2., "Host", false), "room reset retained chat state");
    for (int i = 0; i < 101; ++i)
        chat.receiveHost(Lan::encodeChat({Lan::ChatKind::Message, "Host", std::to_string(i)}));
    const auto history = chat.take();
    require(history.size() == 100 && history.front().text == "1" && history.back().text == "100",
            "chat history did not evict oldest first");

    Player actor(runtime.world);
    WorldMetadata metadata;
    metadata.cheatsEnabled = true;
    const std::string name = "Host";
    CommandExecutor::Context context{false, metadata, actor, runtime, guests, name,
        [&](GameMode mode) { metadata.gameMode = mode; },
        [&](GameRuleId id, GameRuleValue value) { metadata.gameRules.set(id, value); },
        [&](glm::dvec3 position) { actor.teleport(position); },
        [](DimensionId) { return false; }};
    Localization localization;
    const auto execute = [&](const std::string& input) {
        const auto parsed = parseCommand(input);
        require(parsed.command.has_value(), "component command fixture failed to parse");
        return CommandExecutor::execute(context, *parsed.command, localization);
    };
    context.replica = true;
    require(!execute("/gamemode 1").gameModeChanged, "replica executed a host command");
    context.replica = false;
    execute("/xp set @s 3 levels");
    execute("/xp set @a 8 points");
    require(actor.experience().level() == 3 && actor.experience().points() == 0 &&
            guest.player.experience().level() == 0, "invalid multi-target set partially changed experience");
    execute("/xp add Guest 2 levels");
    require(guest.player.experience().level() == 2 && actor.experience().level() == 3,
            "guest name resolved to the wrong actor");
    require(!execute("/gamerule send_command_feedback false").messages.empty() &&
            execute("/xp add @a 1 levels").messages.empty() &&
            !execute("/xp query @s levels").messages.empty() &&
            actor.experience().level() == 4 && guest.player.experience().level() == 3,
            "feedback policy suppressed a query or changed command execution");
}

inline void presentationState() {
    DimensionSimulation runtime;
    Player actor(runtime.world);
    SessionPresentation view;
    FishingView line;
    actor.setPosition({1, 2, 3});
    runtime.daylight.setDay();
    view.beginTick(actor, runtime, line);
    actor.setPosition({3, 2, 3});
    runtime.daylight.setNight();
    line.phase = FishingPhase::Bite;
    require(view.player(true, actor).getPosition().x == 1 && view.player(false, actor).getPosition().x == 3 &&
            view.daylight(true, runtime.daylight).phase() == 0 && !view.fishing(true, line).active(),
            "suspended presentation exposed a partial simulation");
    view.commitPose({1, 2, 3});
    view.commitPose(actor.getPosition());
    require(view.cameraOffset(actor.getPosition(), .5).x == -1, "camera interpolation lost a committed pose");
    view.invalidatePose();
    require(view.cameraOffset(actor.getPosition(), .5).x == 0, "teleport retained camera interpolation");

    int damage = 0, sounds = 0;
    view.hooks.damageFeedback = [&](float) { ++damage; };
    Lan::GameEvent event;
    event.kind = Lan::EventKind::Damage;
    event.owner = 4;
    view.enqueue(event);
    event.epoch = 2;
    view.enqueue(event);
    event.dimension = DimensionId::Nether;
    view.enqueue(event);
    event.dimension = DimensionId::Overworld;
    event.owner = 5;
    view.enqueue(event);
    view.presentEvents(DimensionId::Overworld, {}, {}, 4, 2);
    view.presentEvents(DimensionId::Overworld, {}, {}, 4, 2);
    require(damage == 1, "stale, foreign or duplicate owner feedback");
    SessionFeedback feedback;
    feedback.playExperience = [&](bool level) { sounds += level ? 2 : 1; };
    view.observeExperience(5, 2, true);
    view.presentExperience(feedback);
    view.observeExperience(6, 2, false);
    view.observeExperience(7, 3, false);
    view.presentExperience(feedback);
    view.presentExperience(feedback);
    require(sounds == 2, "replica experience sounds were lost or replayed");
    view.presentLightning({}, {}, {}, false);
    require(view.lightningState().size() == 1, "missing lightning strike");
    view.enqueue(event);
    view.reset();
    view.presentEvents(DimensionId::Overworld, {}, {}, 5, 2);
    require(view.lightningState().empty() && damage == 1, "presentation crossed a dimension reset");
}

inline int run() {
    chatAndCommands();
    presentationState();
    lodScheduling();
    checkpointAndWindows();
    registryAndReplication();
    effects(false);
    effects(true);
    return 0;
}
}
