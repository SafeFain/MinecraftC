#pragma once

#include "game/FallingBlockState.h"
#include "world/RedstoneBlocks.h"

namespace MultiplayerSimulationIntegration {
inline void twoMechanicalReplicas(const std::filesystem::path& assets) {
    const auto root=std::filesystem::temp_directory_path()/
        ("minecraftc-mechanical-replicas-"+std::to_string(RuntimeClock{}.now()));
    const int previous=Config::RENDER_DISTANCE;
    Config::RENDER_DISTANCE=2;
    LodMeshRecorder renderer;
    auto server=std::make_unique<ScenarioSession>(root/"host"/"saves");
    auto& host=*server;
    host.initializeEntityModels(assets,renderer);
    SessionScenario::prepareLanScene(host);
    auto& terrain=SessionScenario::world(host);
    terrain.setBlock(-1,3,3,BlockId::STONE);
    terrain.setBlock(4,18,3,BlockId::SAND);
    require(terrain.placeRedstone({-2,3,3},Redstone::block({Redstone::Kind::Piston,Redstone::Face::East})),
            "replica piston placement");
    host.setLocalSkin(Skins::preset(2));
    require(host.openLanRoom(0,3,true),"mechanical host starts");
    std::array<std::unique_ptr<ScenarioSession>,2> peers;
    double now=0;
    for(size_t i=0;i<peers.size();++i) {
        auto& peer=peers[i];
        peer=std::make_unique<ScenarioSession>(root/("client"+std::to_string(i))/"saves");
        peer->initializeEntityModels(assets,renderer);
        if(!i) {
            auto pixels=std::make_shared<Skins::Pixels>(Skins::visible(Skins::preset(1)));
            peer->setLocalSkin({Skins::Custom,true,59,pixels});
        }
        peer->setLanNickname("Replica"+std::to_string(i));
        require(peer->joinLanRoom("::1",host.lanPort(),now),"mechanical replica joins");
    }
    const auto waitFor=[&](auto ready,const char* message) {
        for(int n=0;n<2000;++n) {
            now+=.005;
            host.pollLan(now);
            bool complete=true;
            for(auto& peer:peers) {
                peer->pollLan(now);
                require(!peer->lanConnectionFailed(),"mechanical replica disconnected");
                SessionScenario::world(*peer).streaming.processCompletedGenerations();
                complete &= peer->lanWorldReady() && ready(*peer);
            }
            if(complete && host.lanGuestCount()==2)return;
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        throw std::runtime_error(message);
    };
    waitFor([](GameSession& peer){
        const auto& world=peer.worldState();
        return world.getLoadedBlock(-1,3,3)==BlockId::STONE &&
               world.getLoadedBlock(0,3,3)==BlockId::AIR && world.getLoadedBlock(4,18,3)==BlockId::SAND;
    },"both replicas must see the original cross-chunk structure");
    const auto otherId=[&]() {
        for(const auto& player:host.roomRoster()) if(player.nickname=="Replica0") return player.id;
        throw std::runtime_error("Missing guest");
    };
    const auto firstId=otherId();
    waitFor([&](GameSession& peer){
        return peer.peerSkin(0) && peer.peerSkin(0)->preset==2 &&
            peers[1]->peerSkin(firstId) && host.peerSkin(firstId);
    },"room skins were not delivered");
    require(peers[1]->peerSkin(firstId)->layers==59 && peers[1]->peerSkin(firstId)->slim &&
            Skins::visible(*peers[1]->peerSkin(firstId))==Skins::visible(peers[0]->playerSkin()),
            "custom skin did not survive host relay");
    require(terrain.placeRedstone({-3,3,3},Redstone::block({Redstone::Kind::Block,Redstone::Face::North,15})),
            "replica piston power");
    const auto falling=[](const GameSession& session) {
        size_t count=0;
        for(const auto& e:session.entityState().entities()) {
            if(e.type!=EntityType::Item)continue;
            const auto state=FallingBlockState::decode(e.pluginState);
            if(state && state->block==BlockId::SAND && state->originY==18)++count;
        }
        return count;
    };
    bool airborne=false,moving=false;
    for(int i=0;i<60;++i) {
        host.updatePlaying(.05f,nullptr,{},false);
        for(int step=0;host.simulationStats().debt && step<512;++step)host.updatePlaying(0,nullptr,{},false);
        require(!host.simulationStats().debt,"mechanical host tick stalled");
        const auto count=falling(host);
        const auto motions=terrain.pistonMotions().size();
        require(count<=1 && motions<=1,"duplicated host transaction");
        waitFor([&](GameSession& peer){
            const auto& world=peer.worldState();
            const bool old=world.getLoadedBlock(-1,3,3)==BlockId::STONE;
            const bool pushed=world.getLoadedBlock(0,3,3)==BlockId::STONE;
            const auto& active=world.pistonMotions();
            // The motion owns the stone while both voxel slots are empty.
            // Count all three representations on every network poll.
            require(active.size()<=1 && int(old)+int(pushed)+int(!active.empty())==1,
                    "partially published cross-chunk piston");
            if(!active.empty()) {
                const auto& motion=active.front();
                require(motion.moves.size()==1 && motion.moves[0].from==Redstone::Position{-1,3,3} &&
                        motion.moves[0].to==Redstone::Position{0,3,3} &&
                        motion.moves[0].block==uint16_t(BlockId::STONE) &&
                        world.getLoadedBlock(-1,3,3)==BlockId::AIR &&
                        world.getLoadedBlock(0,3,3)==BlockId::AIR,
                        "moving replica stone lost its identity or reserved cells");
            }
            return active.size()==motions && (!motions || active.front().age==terrain.pistonMotions().front().age) &&
                   falling(peer)==count &&
                   world.getLoadedBlock(-1,3,3)==terrain.getLoadedBlock(-1,3,3) &&
                   world.getLoadedBlock(0,3,3)==terrain.getLoadedBlock(0,3,3) &&
                   world.getLoadedBlock(4,1,3)==terrain.getLoadedBlock(4,1,3);
        },"replica mechanical state did not converge");
        airborne|=count==1;
        moving|=motions==1;
        if(terrain.getBlock(4,1,3)==BlockId::SAND && !count)break;
    }
    require(moving && airborne && terrain.getBlock(4,1,3)==BlockId::SAND &&
            terrain.getBlock(0,3,3)==BlockId::STONE,"mechanical scene did not complete");
    peers[0]->leaveWorld();
    for(int n=0;n<500 && host.lanGuestCount()==2;++n) {
        now+=.005;
        host.pollLan(now);
        peers[1]->pollLan(now);
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    require(!host.peerSkin(firstId) && !peers[0]->peerSkin(0),"stale room appearance");
    peers[0]->setLocalSkin(Skins::preset(3));
    require(host.lanGuestCount()==1 && peers[0]->joinLanRoom("::1",host.lanPort(),now),
            "replica reconnect failed");
    waitFor([&](GameSession& peer){
        const auto& world=peer.worldState();
        return world.getLoadedBlock(-1,3,3)==terrain.getLoadedBlock(-1,3,3) &&
               world.getLoadedBlock(0,3,3)==BlockId::STONE && world.getLoadedBlock(4,1,3)==BlockId::SAND &&
               !falling(peer) && world.pistonMotions().empty();
    },"reconnect did not restore the committed mechanical state");
    const auto secondId=otherId();
    waitFor([&](GameSession& peer) {
        return peer.peerSkin(0) && peers[1]->peerSkin(secondId) &&
               peers[1]->peerSkin(secondId)->preset==3 && !peers[1]->peerSkin(firstId);
    },"rejoining player kept a stale skin");
    for(auto& peer:peers)peer->leaveWorld();
    host.closeLanRoom();
    host.leaveWorld();
    Config::RENDER_DISTANCE=previous;
}


inline void threeDimensionBarrier(const std::filesystem::path& assets) {
    const auto root=std::filesystem::temp_directory_path()/
        ("minecraftc-dimension-barrier-"+std::to_string(RuntimeClock{}.now()));
    const int previous=Config::RENDER_DISTANCE;
    Config::RENDER_DISTANCE=2;
    LodMeshRecorder renderer;
    ScenarioSession host(root/"host"/"saves");
    host.initializeEntityModels(assets,renderer);
    SessionScenario::prepareLanScene(host);
    const std::array dimensions{DimensionId::Overworld,DimensionId::Nether,DimensionId::Heaven};
    for(auto dimension:dimensions)SessionScenario::netherFlat(host,dimension);
    SessionScenario::player(host).setPosition({.5,65.01,.5});
    require(host.openLanRoom(0,3,true),"three dimension host starts");
    auto ctx=SessionScenario::context(host);
    for(size_t i=1;i<dimensions.size();++i) {
        Lan::PlayerProfile profile;
        profile.identity=Lan::ProfileStore::localIdentity(root/("peer"+std::to_string(i)));
        profile.identity.nickname="Peer"+std::to_string(i);
        profile.dimension=dimensions[i];
        const auto index=uint32_t(profile.dimension);
        profile.positioned[index]=true;
        profile.positions[index]={.5,65.01,.5};
        Lan::ProfileStore(host.pluginWorldDirectory()/"players").save(profile);
        auto& wire=ctx->extraClients.emplace_back(std::make_unique<Lan::Client>());
        require(wire->join("::1",host.lanPort(),GameSession::lanCompatibility(),
                           profile.identity,ctx->networkTime),"dimension peer starts");
        for(int n=0;n<2000 && (host.lanGuestCount()<i ||
            wire->state()!=Lan::Client::State::Connected);++n) SessionScenario::pumpExtra(host);
        require(host.lanGuestCount()==i && wire->state()==Lan::Client::State::Connected,
                "dimension peer connected");
        auto& guest=SessionScenario::guest(host,wire->peerId());
        require(guest.profile.dimension==dimensions[i],"saved guest dimension restored");
    }
    host.updatePlaying(0,nullptr,{},false);
    std::array<uint64_t,3> start{};
    for(size_t i=0;i<dimensions.size();++i) {
        auto& model=SessionScenario::runtime(host,dimensions[i]);
        start[i]=model.ticks;
        for(int x=-9;x<9;++x)for(int z=-9;z<9;++z)
            model.world.setBlock(x,68,z,BlockId::WATER);
    }
    int commits = 0;
    GameSession::Feedback feedback;
    feedback.tickCommitted = [&] { ++commits; };
    for(int tick=1;tick<=12;++tick) {
        if (tick == 1) feedback.simulationSlice = std::chrono::nanoseconds::zero();
        else feedback.simulationSlice.reset();
        host.updatePlaying(.05f,nullptr,feedback,false);
        if (tick == 1) require(host.tickInProgress() && !commits, "zero slice committed early");
        for(int slice=0;slice<512 && host.simulationStats().debt;++slice) {
            for(size_t i=0;i<dimensions.size();++i)
                require(SessionScenario::runtime(host,dimensions[i]).ticks==start[i]+tick-1,
                        "no dimension publishes a partial host tick");
            host.updatePlaying(0,nullptr,feedback,false);
        }
        require(commits == tick, "dimension barrier must emit one host commit");
        for(size_t i=0;i<dimensions.size();++i)
            require(SessionScenario::runtime(host,dimensions[i]).ticks==start[i]+tick,
                    "active dimensions commit once together");
        SessionScenario::pumpExtra(host);
    }
    require(host.lanGuestCount()==2,"both dimension peers remained connected");
    Config::RENDER_DISTANCE=previous;
}

inline int run(const std::filesystem::path& assets) {
    {
        EntityAiScenarios::Scene scene(assets);
        Player guest(scene.world); guest.configureRules(GameMode::Survival, Difficulty::Normal);
        scene.player.setPosition({.5,1,.5}); guest.setPosition({.5,1,2.5});
        scene.mobs.strikeLightning(std::vector<EntityPlayerView>{{0,&scene.player,true,true}, {7,&guest,true,true}}, {0,1,0});
        require(scene.player.survivalStats().health() == 15 && guest.survivalStats().health() == 15,
                "one lightning strike damages each eligible participant once");
    }
    {
        EntityAiScenarios::Scene scene(assets);
        Player guest(scene.world);
        guest.configureRules(GameMode::Survival, Difficulty::Normal);
        guest.setPosition(scene.player.getPosition());
        scene.mobs.spawnItem({.5, 1.2, .5}, {ItemId::DIAMOND, 1, 0});
        scene.mobs.update(std::vector<EntityPlayerView>{{9, &scene.player, true, true},
                          {2, &guest, true, true}}, .01f, false, false);
        require(guest.inventory().slot(0).id == ItemId::DIAMOND &&
                scene.player.inventory().slot(0).empty() && scene.mobs.entities().empty(),
                "contended pickup awards item once in stable identity order");
    }
    {
        EntityAiScenarios::Scene scene(assets);
        Player guest(scene.world);
        guest.configureRules(GameMode::Survival, Difficulty::Normal);
        scene.player.setPosition({.5, 1, 5.5});
        guest.setPosition({.5, 1, 2.5});
        scene.mobs.spawnArrow({.5, 2, .5}, {0, 0, 20}, 4, false);
        scene.mobs.update(std::vector<EntityPlayerView>{{1, &scene.player, true, false},
                          {2, &guest, true, false}}, .3f, false, false);
        require(guest.survivalStats().health() < 20 && scene.player.survivalStats().health() == 20,
                "arrow contacts first participant in physical flight order");
    }
    {
        EntityAiScenarios::Scene scene(assets);
        Player guest(scene.world); guest.configureRules(GameMode::Survival, Difficulty::Normal);
        scene.player.setPosition({.5, 1, .5}); guest.setPosition({.5, 1, 2.5});
        const auto views = std::vector<EntityPlayerView>{{0, &scene.player, true, false}, {7, &guest, true, false}};
        const MeleeAttackRequest attack{3, 4, false, false, false};
        require(!scene.mobs.attackRay(scene.player.getEyePosition(), {0, 0, 1}, attack, 0).foundTarget && guest.survivalStats().health() == 20,
                "PvP is disabled by default");
        scene.mobs.setPvpPlayers(true, views);
        require(scene.mobs.attackRay(scene.player.getEyePosition(), {0, 0, 1}, attack, 0).primaryDamaged && guest.survivalStats().health() == 16,
                "enabled PvP uses player AABB melee and survival damage");
        guest.survivalStats().resetAfterRespawn(); guest.resetDamageImmunity();
        scene.world.setBlock(0, 2, 1, BlockId::STONE);
        require(!scene.mobs.attackRay(scene.player.getEyePosition(), {0, 0, 1}, attack, 0).foundTarget && guest.survivalStats().health() == 20,
                "solid block occludes player melee");
        scene.world.setBlock(0, 2, 1, BlockId::AIR);
        scene.mobs.spawnArrow({.5, 2.2, .5}, {0, 0, 12}, 4, true, 0);
        scene.mobs.update(views, .2f, false, false);
        require(guest.survivalStats().health() < 20 && scene.player.survivalStats().health() == 20,
                "PvP arrow hits another player and excludes its identified shooter");
        guest.survivalStats().resetAfterRespawn(); guest.resetDamageImmunity();
        scene.mobs.setPvpPlayers(false, views);
        scene.mobs.spawnArrow({.5, 2.2, .5}, {0, 0, 12}, 4, true, 0);
        scene.mobs.update(views, .2f, false, false);
        require(guest.survivalStats().health() == 20, "disabling PvP excludes friendly projectile damage");
    }
    {
        EntityAiScenarios::Scene scene(assets);
        Player guest(scene.world);
        guest.configureRules(GameMode::Survival, Difficulty::Normal);
        scene.player.setPosition({2.5, 1, .5});
        guest.setPosition({-2.5, 1, .5});
        scene.mobs.primeTnt({0, 1, 0}, .05f, false);
        scene.mobs.update(std::vector<EntityPlayerView>{{1, &scene.player, true, false},
                          {2, &guest, true, false}}, .1f, false, false);
        require(guest.survivalStats().health() < 20 && scene.player.survivalStats().health() < 20,
                "one TNT detonation damages all exposed participants");
        require(scene.mobs.takeExplosionEvents().size() == 1,
                "multiplayer dimension simulates a detonation exactly once");
    }
    {
        EntityAiScenarios::Scene scene(assets);
        Player guest(scene.world);
        guest.configureRules(GameMode::Survival, Difficulty::Normal);
        scene.player.setPosition({.5, 1, 8.5});
        guest.setPosition({.5, 1, 3.5});
        const auto zombie = scene.add(EntityType::Zombie, {.5, 1, .5});
        auto views = std::vector<EntityPlayerView>{{1, &scene.player, true, false}, {2, &guest, true, false}};
        for (int frame = 0; frame < 10; ++frame) scene.mobs.update(views, .02f, false, false);
        require(scene.mobs.entityById(zombie)->ai.hasTarget &&
                scene.mobs.entityById(zombie)->ai.targetPlayerId == 2,
                "mob acquires nearest visible eligible player");
        scene.player.setPosition({.5, 1, 2.5});
        scene.mobs.update(views, .05f, false, false);
        require(scene.mobs.entityById(zombie)->ai.targetPlayerId == 2,
                "retained mob target cannot change during an attack or memory interval");
        scene.mobs.update(std::vector<EntityPlayerView>{{1, &scene.player, true, false}}, .1f, false, false);
        require(scene.mobs.entityById(zombie)->ai.targetPlayerId == 1,
                "departed target invalidates before reacquisition");
    }
    {
        EntityAiScenarios::Scene scene(assets);
        GameRuleSet rules;
        rules.set(GameRuleId::RandomTickSpeed, GameRuleValue::integer(1000));
        scene.world.ticks.setGameRules(rules);
        scene.world.setBlock(-1, 1, -1, farmlandForMoisture(7));
        scene.world.setBlock(-1, 2, -1, BlockId::WHEAT_0);
        WorldRuntimeFixture::chunk(scene.world, -1, -1)->setSkyLight(15, 3, 15, 15);
        for (uint64_t tick = 1; tick <= 100; ++tick)
            scene.world.ticks.tickSurvival(std::vector<glm::dvec3>{{1000, 1, 1000}, {0, 1, 0}}, tick, true);
        require(scene.world.getBlock(-1, 2, -1) > BlockId::WHEAT_0,
                "guest vicinity participates in shared random ticks");
        rules.set(GameRuleId::FireSpreadRadiusAroundPlayer, GameRuleValue::integer(2));
        scene.world.ticks.setGameRules(rules);
        scene.world.setBlock(0, 1, 0, BlockId::FIRE);
        scene.world.setBlock(1, 1, 0, BlockId::PLANKS);
        WeatherSystem weather; weather.reset(42);
        for (uint64_t tick = 101; tick <= 500; ++tick)
            scene.world.ticks.tickWeather(weather, true, tick);
        require(scene.world.getBlock(0, 1, 0) != BlockId::FIRE ||
                scene.world.getBlock(1, 1, 0) != BlockId::PLANKS,
                "fire radius measures distance to any participant");
    }
    {
        WorldRuntime world;
        world.streaming.setLocalRenderEnabled(false);
        world.streaming.setAdditionalStreamingInterests({{100, -100, 2}});
        world.streaming.update({1600, 65, -1600}, 3);
        require(world.getActiveChunks().empty() && world.getSimulationChunks().size() == 3,
                "guest-only dimension allocates CPU terrain without a local render target");
    }
    {
        WorldRuntime replica;
        replica.setReplicaMode(true);
        replica.streaming.update({.5, 65, .5}, 1);
        replica.streaming.enqueueGeneration();
        replica.streaming.processCompletedGenerations();
        require(!WorldRuntimeFixture::chunk(replica, 0, 0)->generated.load(), "replica never generates authoritative near terrain");
        std::vector<uint16_t> blocks(Config::CHUNK_VOLUME, static_cast<uint16_t>(BlockId::AIR));
        blocks[0] = static_cast<uint16_t>(BlockId::STONE);
        require(!replica.replication.installReplicaSnapshot(500, 500, blocks), "unsolicited snapshots cannot allocate remote terrain");
        require(replica.replication.installReplicaSnapshot(0, 0, blocks), "requested snapshot installs authoritative blocks");
        replica.streaming.processCompletedGenerations();
        require(replica.getBlock(0, Config::WORLD_MIN_Y, 0) == BlockId::STONE &&
                WorldRuntimeFixture::chunk(replica, 0, 0)->lightingInitialized.load(), "snapshot derives local light before meshing");
        auto changed = blocks;
        changed[0] = static_cast<uint16_t>(BlockId::GLASS);
        const std::vector<uint16_t> truncated(1);
        const WorldReplication::ReplicaColumn invalid[] = {{0, 0, changed}, {500, 500, truncated}};
        require(!replica.replication.installReplicaBatch(1, invalid, {}) &&
                replica.getBlock(0, Config::WORLD_MIN_Y, 0) == BlockId::STONE &&
                !replica.findResidentChunk(500, 500), "failed companion must leave entire batch untouched");
        require(!replica.replication.installReplicaEdits(0, 0, {{0, BlockId::GLASS}, {0, BlockId::STONE}}),
                "duplicate delta indices reject atomically");
        require(replica.getBlock(0, Config::WORLD_MIN_Y, 0) == BlockId::STONE,
                "rejected delta preserves terrain");
        require(replica.replication.installReplicaEdits(0, 0, {{0, BlockId::GLASS}}) &&
                replica.getBlock(0, Config::WORLD_MIN_Y, 0) == BlockId::GLASS,
                "validated delta updates replica terrain");
        require(!replica.hasModifiedChunks(), "replica snapshots and deltas never create saved player edits");
    }
    threeDimensionBarrier(assets);
    twoMechanicalReplicas(assets);
    std::cout << "Multiplayer simulation integration tests passed\n";
    return 0;
}
}
