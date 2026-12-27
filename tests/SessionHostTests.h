#pragma once

#include "app/GuestRegistry.h"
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

inline int run() {
    registryAndReplication();
    effects(false);
    effects(true);
    return 0;
}
}
