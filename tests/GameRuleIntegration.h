#pragma once
#include "HostReplay.h"
#include "game/SimulationCheckpoint.h"
#include "game/SurvivalStats.h"
#include "core/InputCodes.h"
#include "world/BulkBlockEdit.h"
#include "world/FluidLogic.h"
#include <stdexcept>

namespace GameRuleIntegration {
inline void check(bool value,const char* message) { if (!value) throw std::runtime_error(message); }
inline void rule(WorldRuntime& world, GameRuleId id, GameRuleValue value) {
    GameRuleSet rules=world.gameRules(); check(rules.set(id,value),"test rule invalid"); world.ticks.setGameRules(rules);
}
inline int run(const std::filesystem::path& assets,const std::filesystem::path& replayDirectory) {
    check(explosionDropSurvives(1717986918u,2.5f,true) && !explosionDropSurvives(1717986919u,2.5f,true),
        "fractional explosion probability truncated");
    check(explosionDropSurvives(UINT32_MAX,4.0f,false) && !explosionDropSurvives(UINT32_MAX,4.0f,true),
        "explosion decay toggle ignored");
    const auto root=std::filesystem::temp_directory_path()/"minecraftc-gamerule-integration";
    std::filesystem::remove_all(root);
    {
        ScenarioSession session(root);
        Localization localization;
        auto run=[&](const char* text) { return runCommand(session,localization,text); };
        SessionScenario::setCheats(session,false);
        check(run("/gamerule keep_inventory true").messages[0]=="message.cheats_disabled","rule cheats gate missing");
        SessionScenario::setCheats(session,true);
        check(!session.metadata().gameRules.boolean(GameRuleId::KeepInventory),"denied mutation changed state");
        run("/gamerule keepInventory true");
        check(SessionScenario::world(session).gameRules().boolean(GameRuleId::KeepInventory),"live rule not synchronized");
        const auto before=session.daylightState().phase();
        run("/gamerule doDaylightCycle false"); session.updateDaylight(100,true);
        check(session.daylightState().phase()==before,"frozen time advances");
        run("/time set night"); check(session.daylightState().phase()!=before,"explicit time command blocked");
        run("/gamerule advance_time true"); const auto night=session.daylightState().phase(); session.updateDaylight(1,true);
        check(session.daylightState().phase()!=night,"time resume fails");
        run("/weather thunder"); run("/gamerule advance_weather false");
        const auto timer=session.weatherState().saveState().rainTicks;
        SessionScenario::tickWeather(session);
        check(session.weatherState().saveState().rainTicks==timer,"weather timer changed while disabled");
        run("/weather clear"); check(!session.weatherState().raining(),"explicit weather command blocked");
        run("/weather thunder"); run("/gamerule players_sleeping_percentage 101");
        const auto preSleep=session.daylightState().phase();
        SessionScenario::sleepChoice(session,{});
        check(session.daylightState().phase()==preSleep && session.weatherState().thundering(),"sleep threshold ignored");
        run("/gamerule players_sleeping_percentage 100"); run("/gamerule advance_time false");
        SessionScenario::sleepChoice(session,{});
        check(session.daylightState().phase()==preSleep && session.weatherState().thundering(),"sleep bypasses frozen rules");
        run("/gamerule advance_time true"); run("/gamerule advance_weather true");
        SessionScenario::sleepChoice(session,{});
        check(session.daylightState().phase()!=preSleep && !session.weatherState().raining(),"normal sleep no longer resets environment");
        const auto help=run("/help gamerule keep_inventory");
        for(const char* key:{"message.gamerule_help","gamerule.description.keep_inventory","message.gamerule_implemented"})
            check(std::find(help.messages.begin(),help.messages.end(),localization.text(key))!=help.messages.end(),
                "single rule help omitted syntax, description or support status");
        check(run("/gamerule raids false").messages.back()=="message.gamerule_unavailable","missing mechanism hidden");
        run("/gamerule send_command_feedback false");
        check(run("/gamerule keep_inventory").messages.size()==1,"query feedback suppressed");
        check(run("/gamerule keep_inventory false").messages.empty(),"silent setter reports feedback");
        check(!run("/help").messages.empty(),"help suppressed");
        const auto silentUnavailable=run("/gamerule raids true");
        check(silentUnavailable.messages.size()==1 && silentUnavailable.messages[0]=="message.gamerule_unavailable",
            "silent setter hides support warning or retains success feedback");
        check(!run("/gamerule send_command_feedback true").messages.empty(),"feedback restore has no acknowledgement");
        session.inventory().slot(0)={ItemId::DIAMOND,3,0};
        run("/gamerule keep_inventory true"); SessionScenario::die(session);
        check(session.inventory().slot(0).count==3 && SessionScenario::entities(session).entities().empty(),"kept inventory still drops");
        run("/gamerule keep_inventory false"); SessionScenario::die(session);
        check(session.inventory().slot(0).empty() && !SessionScenario::entities(session).entities().empty(),"normal death no longer drops");
    }
    {
        EntityAiScenarios::Scene scene(assets);
        for (auto pair : {std::pair{DamageCause::Fall,GameRuleId::FallDamage},
                          std::pair{DamageCause::Drowning,GameRuleId::DrowningDamage},
                          std::pair{DamageCause::Fire,GameRuleId::FireDamage}}) {
            rule(scene.world,pair.second,GameRuleValue::boolean(false));
            scene.player.survivalStats().set(20,20,5,0); scene.player.resetDamageImmunity();
            DamageSourceInfo damage; damage.cause=pair.first; damage.amount=4;
            check(scene.player.takeDamage(damage).appliedDamage==0,"disabled damage applied");
            damage.cause=DamageCause::Melee;
            check(scene.player.takeDamage(damage).appliedDamage>0,"other damage was also disabled");
            rule(scene.world,pair.second,GameRuleValue::boolean(true)); scene.player.resetDamageImmunity(); damage.cause=pair.first;
            check(scene.player.takeDamage(damage).appliedDamage>0,"damage enable failed");
        }
        rule(scene.world,GameRuleId::NaturalHealthRegeneration,GameRuleValue::boolean(false));
        scene.player.survivalStats().set(10,20,5,0); scene.player.setSleepingVisual(true,1); scene.player.update(1);
        check(scene.player.survivalStats().health()==10,"disabled regeneration heals");
        scene.player.survivalStats().set(10,0,0,0); scene.player.update(4);
        check(scene.player.survivalStats().health()<10,"disabling regeneration stops starvation");
        rule(scene.world,GameRuleId::NaturalHealthRegeneration,GameRuleValue::boolean(true));
        scene.player.survivalStats().set(10,20,5,0); scene.player.update(1);
        check(scene.player.survivalStats().health()>10,"regeneration does not resume");
    }
    {
        ScenarioSession session(root);
        SessionScenario::flatRuleScene(session);
        GameRuleSet rules; rules.set(GameRuleId::KeepInventory,GameRuleValue::boolean(true));
        SessionScenario::setRules(session,rules);
        int deathScreens=0,deathMessages=0;
        GameSession::Feedback feedback; feedback.playerDied=[&]{++deathScreens;};
        feedback.playerDeathMessage=[&]{++deathMessages;};
        SessionScenario::player(session).survivalStats().damage(100);
        session.updatePlaying(0,nullptr,feedback);
        check(session.isPlayerDead() && deathScreens==1 && deathMessages==1,"normal death screen/message missing");
        session.respawn(0);
        const auto position=session.playerState().getPosition();
        check(std::abs(position.x-.5)<=10 && std::abs(position.z-.5)<=10 && position.y>0,
            "safe respawn escaped radius");
        rules.set(GameRuleId::ImmediateRespawn,GameRuleValue::boolean(true));
        rules.set(GameRuleId::ShowDeathMessages,GameRuleValue::boolean(false));
        rules.set(GameRuleId::RespawnRadius,GameRuleValue::integer(0));
        SessionScenario::setRules(session,rules);
        SessionScenario::player(session).survivalStats().damage(100);
        session.updatePlaying(0,nullptr,feedback);
        check(!session.isPlayerDead() && session.playerState().survivalStats().health()==20 && deathScreens==1 && deathMessages==1,
            "immediate respawn or death-message suppression ignored");
        check(session.playerState().getPosition().x==.5 && session.playerState().getPosition().z==.5,"zero respawn radius not exact");
    }
    for (bool enabled : {false,true}) {
        EntityAiScenarios::Scene scene(assets);
        scene.mobs.setNaturalSpawningEnabled(true);
        rule(scene.world,GameRuleId::SpawnMobs,GameRuleValue::boolean(enabled));
        for(int i=0;i<8;++i)scene.step(4.01f);
        check(scene.mobs.entities().empty()!=enabled,"natural spawning switch ignored");
        check(scene.mobs.spawnMob(EntityType::Cow,{.5,1,.5}),"natural spawning switch blocks spawn egg path");
        const auto saved=scene.mobs.saveEntities(); scene.mobs.clear();scene.mobs.loadEntities(saved);
        check(scene.mobs.entities().size()==saved.size(),"natural spawn rule blocks restored entities");
        auto pending=saved.back();
        pending.simulation.actionCooldown=.75f;
        pending.simulation.burningSeconds=2.f;
        pending.simulation.burnDamageSeconds=.35f;
        pending.simulation.immunity=.25f;
        pending.simulation.lastDamage=3.f;
        pending.simulation.flags=EntitySimulationState::Attacking|EntitySimulationState::ImpactResolved;
        pending.simulation.attackElapsed=.4f;
        pending.simulation.attack={.65f,.3f,EntityAttackEvent::Melee};
        scene.mobs.clear();
        scene.mobs.loadEntities({pending});
        const auto restored=scene.mobs.saveEntities().at(0).simulation;
        check(restored.flags==pending.simulation.flags && restored.attackElapsed==.4f &&
              restored.attack.duration==.65f && restored.attack.impact==.3f &&
              restored.actionCooldown==.75f && restored.burningSeconds==2.f &&
              restored.burnDamageSeconds==.35f && restored.immunity==.25f && restored.lastDamage==3.f,
              "entity reload reset a timer or rearmed an already delivered impact");
    }
    {
        EntityAiScenarios::Scene scene(assets);
        scene.mobs.setNaturalSpawningEnabled(true);
        rule(scene.world,GameRuleId::SpawnMonsters,GameRuleValue::boolean(false));
        for(int i=0;i<8;++i)scene.step(4.01f);
        check(scene.mobs.entities().empty(),"monster switch substitutes animals for blocked night monsters");
        for(int i=0;i<8;++i)scene.mobs.update(scene.player,4.01f,true,false,false,false,false,false,6000);
        check(!scene.mobs.entities().empty(),"monster switch prevents daytime passive spawning");
        for(const auto& entity:scene.mobs.entities())check(entity.type==EntityType::Cow || entity.type==EntityType::Pig ||
            entity.type==EntityType::Sheep || entity.type==EntityType::Chicken,"disabled natural monster spawned");
    }
    {
        EntityAiScenarios::Scene scene(assets);
        rule(scene.world,GameRuleId::TntExplosionDropDecay,GameRuleValue::boolean(false));
        check(scene.world.placeBed({-1,1,0},BedDirection::East),"blast fixture seam bed");
        scene.mobs.explodeAt({0,1.5,.5},3,{});
        int beds=0;
        for(const auto& entity:scene.mobs.entities())
            if(entity.type==EntityType::Item && entity.item.id==ItemId::WHITE_BED)beds+=entity.item.count;
        check(beds==1 && scene.world.getBlock(-1,1,0)==BlockId::AIR &&
              scene.world.getBlock(0,1,0)==BlockId::AIR,"paired explosion duplicated bed loot");
    }
    for (bool enabled : {false,true}) {
        EntityAiScenarios::Scene scene(assets);
        rule(scene.world,GameRuleId::MobDrops,GameRuleValue::boolean(enabled));
        scene.add(EntityType::Cow,{.5,1,.5}); MeleeAttackRequest hit; hit.reach=6; hit.damage=100;
        scene.mobs.attackRay({-2,1.6,.5},{1,0,0},hit); scene.step();
        const bool drops=std::any_of(scene.mobs.entities().begin(),scene.mobs.entities().end(),[](const Entity& e){return e.type==EntityType::Item;});
        check(drops==enabled,"mob loot switch ignored");
    }
    for (bool enabled : {false,true}) {
        EntityAiScenarios::Scene scene(assets);
        rule(scene.world,GameRuleId::BlockDrops,GameRuleValue::boolean(enabled));
        scene.player.setMouseLocked(true);scene.player.setEntityManager(&scene.mobs);
        auto& stack=scene.player.inventory().slot(0);
        stack={ItemId::TORCH,2,0};
        scene.player.setOrientation(0,0);
        scene.block(0,2,3,BlockId::GLASS);
        scene.player.handleMouseButton(MouseButton::Right,ButtonAction::Press);
        check(scene.world.getBlock(0,2,2)==BlockId::WALL_TORCH_NORTH && stack.count==1,
              "wall placement did not follow the clicked face or consume one torch");
        scene.world.setBlock(0,2,3,BlockId::AIR);
        check(scene.world.getBlock(0,2,2)==BlockId::AIR &&
              scene.world.effects.takeSupportDrops().size()==(enabled ? 1u : 0u),"torch drop rule ignored");
        scene.player.update(.3f);
        scene.player.setOrientation(0,89);
        scene.block(0,4,0,BlockId::STONE);
        scene.player.handleMouseButton(MouseButton::Right,ButtonAction::Press);
        check(scene.world.getBlock(0,3,0)==BlockId::AIR && stack.count==1,
              "ceiling placement installed or consumed a torch");
        scene.player.setOrientation(0,0);
        stack.clear();
        scene.block(0,2,3,BlockId::DIRT);
        scene.player.handleMouseButton(MouseButton::Left,ButtonAction::Press);scene.player.update(5);
        check(scene.world.getBlock(0,2,3)==BlockId::AIR,"mining fixture did not break dirt");
        bool inventoryDrop=false;
        for(const auto& stack:scene.player.inventory().storage()) if(stack.id==ItemId::DIRT)inventoryDrop=true;
        check(inventoryDrop==enabled,"mined block drop switch ignored");
    }
    for (bool enabled : {false,true}) {
        EntityAiScenarios::Scene scene(assets);
        rule(scene.world,GameRuleId::MobGriefing,GameRuleValue::boolean(enabled));
        scene.add(EntityType::Blastling,{.5,1,.5});scene.player.setPosition({1.5,1,.5});
        for(int frame=0;frame<180 && scene.mobs.takeExplosionEvents().empty();++frame)scene.step(1.0f/60,true);
        check((scene.world.getBlock(0,0,0)==BlockId::AIR)==enabled,"mob explosion block griefing switch ignored");
        check(scene.player.survivalStats().health()<20,"mob griefing switch disabled explosion damage");
    }
    for (bool enabled : {false,true}) {
        EntityAiScenarios::Scene scene(assets);
        rule(scene.world,GameRuleId::TntExplodes,GameRuleValue::boolean(enabled));
        scene.block(0,1,0,BlockId::DIRT); scene.mobs.primeTnt({0,1,0},.05f,false); scene.step(.1f);
        check((scene.world.getBlock(0,1,0)==BlockId::AIR)==enabled,"TNT explosion toggle ignored");
    }
    for (bool enabled : {false,true}) {
        EntityAiScenarios::Scene scene(assets);
        rule(scene.world,GameRuleId::WaterSourceConversion,GameRuleValue::boolean(enabled));
        scene.world.setBlock(0,1,0,BlockId::WATER);scene.world.setBlock(2,1,0,BlockId::WATER);
        scene.world.setBlock(1,1,0,fluidBlockFromAmount(false,6,false));
        for (uint64_t tick=1;tick<30;++tick) scene.world.ticks.tickFluids(tick);
        const auto state=decodeFluidState(scene.world.getBlock(1,1,0));
        check(state && state->source==enabled,"water source conversion toggle ignored");
    }
    {
        EntityAiScenarios::Scene scene(assets);
        const auto village=scene.world.locateStructure(StructureType::Village,0,0);
        check(village.has_value(),"population fixture village missing");
        std::vector<WorldGenerator::VillageSpawnRequest> requests;
        std::pair<int,int> key;
        for(int dx=-2;dx<=2 && requests.empty();++dx)for(int dz=-2;dz<=2 && requests.empty();++dz) {
            key={World::worldToChunkX(village->x)+dx,World::worldToChunkZ(village->z)+dz};
            requests=scene.world.villageSpawnsForChunk(key.first,key.second);
        }
        check(!requests.empty(),"population fixture requests missing");
        Chunk* chunk=WorldRuntimeFixture::chunk(scene.world, key.first,key.second);chunk->generated=true;
        for(const auto& request:requests)scene.block(static_cast<int>(std::floor(request.position.x)),
            static_cast<int>(std::floor(request.position.y))-1,static_cast<int>(std::floor(request.position.z)),BlockId::STONE);
        scene.world.streaming.update(requests.front().position,0);
        SaveStore store(root/"population");
        WorldMetadata::PersistedEntity cow; cow.type=static_cast<uint8_t>(EntityType::Cow); cow.health=10;
        cow.position=requests.front().position+glm::dvec3(0,4,0);store.saveChunkEntities(key.first,key.second,{cow});
        scene.mobs.setSaveStore(&store);scene.mobs.setNaturalSpawningEnabled(true);
        rule(scene.world,GameRuleId::SpawnMobs,GameRuleValue::boolean(false));scene.mobs.syncChunks();
        check(scene.mobs.entities().size()==1 && store.loadChunkEntityPopulationVersion(key.first,key.second)==0,
            "disabled population blocks restore or consumes population revision");
        rule(scene.world,GameRuleId::SpawnMobs,GameRuleValue::boolean(true));scene.mobs.syncChunks();
        const size_t populated=scene.mobs.entities().size();
        check(populated>1 && store.loadChunkEntityPopulationVersion(key.first,key.second)==1,"re-enabled village population fails");
        rule(scene.world,GameRuleId::SpawnMobs,GameRuleValue::boolean(false));scene.mobs.syncChunks();
        rule(scene.world,GameRuleId::SpawnMobs,GameRuleValue::boolean(true));scene.mobs.syncChunks();
        check(scene.mobs.entities().size()==populated,"population toggle duplicates restored entities");
    }
    {
        EntityAiScenarios::Scene scene(assets);
        auto& w=scene.world;
        w.setBlock(-1,3,1,BlockId::LEAVES);
        auto* cold=WorldRuntimeFixture::chunk(w, 0,0);
        const auto previousLifecycle=cold->lifecycle.load();
        cold->generated=false;
        cold->lifecycle=Chunk::LifecycleState::Generating;
        check(w.queryState(0,3,1)==World::QueryState::Loading &&
              w.queryState(0,Config::WORLD_MAX_Y,1)==World::QueryState::OutsideWorld,
              "chunk availability classification");
        size_t boundaryBudget=2048;
        WorldRuntimeFixture::simulation(w).onRandomTick({-1,3,1},BlockId::LEAVES,0,boundaryBudget);
        w.ticks.tickInteractiveBlocks([](const auto&){return false;});
        check(w.boundaryWaitCount()==1,"leaf did not subscribe to missing neighbor");
        const auto executions=w.updateStats().executed;
        for(int n=0;n<41;++n)w.ticks.tickInteractiveBlocks([](const auto&){return false;});
        check(w.updateStats().executed==executions && w.getBlock(-1,3,1)==BlockId::LEAVES,
              "unknown canopy was polled or destroyed");
        cold->setBlock(0,3,1,BlockId::WOOD);
        cold->lifecycle=previousLifecycle;
        cold->generated=true;
        w.ticks.tickInteractiveBlocks([](const auto&){return false;});
        check(w.boundaryWaitCount()==0 && w.updateStats().executed==executions+1 &&
              w.getBlock(-1,3,1)==BlockId::LEAVES,"missing canopy activation or duplicate wake");
        w.setBlock(0,3,1,BlockId::AIR);
        w.placePlayerBlock({1,3,1},BlockId::LEAVES);
        rule(w,GameRuleId::RandomTickSpeed,GameRuleValue::integer(0));
        w.ticks.tickSurvival({0,1,0},1,false);
        check(w.getBlock(-1,3,1)==BlockId::LEAVES,"zero speed preserves canopy");
        rule(w,GameRuleId::RandomTickSpeed,GameRuleValue::integer(3));
        size_t budget=2048;
        w.setBlock(0,3,1,BlockId::WOOD);
        WorldRuntimeFixture::simulation(w).onRandomTick({-1,3,1},BlockId::LEAVES,0,budget);
        w.ticks.tickInteractiveBlocks([](const auto&){return false;});
        check(w.getBlock(-1,3,1)==BlockId::LEAVES,"negative seam trunk reconnect");
        const auto hits=w.naturalStats().leafHits;
        WorldRuntimeFixture::simulation(w).onRandomTick({-1,3,1},BlockId::LEAVES,0,budget);
        w.ticks.tickInteractiveBlocks([](const auto&){return false;});
        check(w.naturalStats().leafHits==hits+1,"connected path not reused next tick");
        w.setBlock(0,3,1,BlockId::AIR);
        WorldRuntimeFixture::simulation(w).onRandomTick({-1,3,1},BlockId::LEAVES,0,budget);
        WorldRuntimeFixture::simulation(w).onRandomTick({1,3,1},BlockId::LEAVES,0,budget);
        w.ticks.tickInteractiveBlocks([](const auto&){return false;});
        check(w.getBlock(-1,3,1)==BlockId::AIR && w.getBlock(1,3,1)==BlockId::LEAVES,"only natural leaves decay");
    }
    {
        EntityAiScenarios::Scene scene(assets);
        auto& w=scene.world;
        bool blocked=true;
        BulkBlockEdit bulk(4,[&](size_t i,BulkBlockEdit::Group& group) {
            group.push_back({{int(i),4,2},BlockId::STONE});
            group.push_back({{int(i),blocked && i==1?Config::WORLD_MAX_Y:5,2},BlockId::STONE});
        });
        check(bulk.step(w.edits,4)==BulkBlockEdit::Result::Blocked && !bulk.completed() &&
              w.getBlock(0,4,2)==BlockId::AIR,"bulk edit split a rejected slice");
        blocked=false;
        check(bulk.step(w.edits,1)==BulkBlockEdit::Result::Pending && bulk.completed()==1 &&
              w.getBlock(0,5,2)==BlockId::STONE,"bulk split an atomic group");
        check(bulk.step(w.edits,3)==BulkBlockEdit::Result::Pending && bulk.completed()==2,
              "bulk consumed the look-ahead group");
        check(bulk.step(w.edits,4)==BulkBlockEdit::Result::Complete && w.getBlock(3,5,2)==BlockId::STONE,
              "bulk resume lost writes");
        w.setBlock(-1,1,3,BlockId::STONE);
        w.setBlock(0,1,3,BlockId::STONE);
        check(w.placeBed({-1,2,3},BedDirection::East),"atomic seam bed placement");
        auto replace=w.edits.beginBlockEditBatch();
        replace.setBlock({0,2,3},BlockId::STONE);
        check(replace.commit() && w.getBlock(-1,2,3)==BlockId::AIR &&
              w.getBlock(0,2,3)==BlockId::STONE,"batch left half of a seam bed");
        auto failed=w.edits.beginBlockEditBatch();
        failed.setBlock({-1,2,-1},BlockId::STONE);
        failed.setBlock({0,Config::WORLD_MAX_Y,0},BlockId::STONE);
        check(!failed.commit() && w.getBlock(-1,2,-1)==BlockId::AIR,"invalid batch wrote partial state");
        auto batch=w.edits.beginBlockEditBatch();
        batch.setBlock({-1,2,-1},BlockId::STONE);
        batch.setBlock({-1,2,-1},BlockId::LEAVES);
        batch.setBlock({0,18,0},BlockId::LEAVES);
        check(batch.commit() && w.getBlock(-1,2,-1)==BlockId::LEAVES,"batch final write lost");
        rule(w,GameRuleId::RandomTickSpeed,GameRuleValue::integer(INT32_MAX));
        const auto start=w.randomDraws();
        size_t steps=0;
        while(!w.ticks.stepRandomTicks({{0,1,0}},1,false,7))
            check(++steps<100000,"random tick cursor stalled");
        const auto draws=w.randomDraws()-start;
        check(draws>=8192 && draws%4096==0 && steps==(draws-1)/7,
              "per-section random draw quota or slice accounting");
        rule(w,GameRuleId::RandomTickSpeed,GameRuleValue::integer(0));
        w.ticks.tickSurvival({0,1,0},2,false);
        check(w.randomDraws()==start+draws,"zero speed sampled random cells");
    }
    {
        // Same sections and input, different worker counts and draw boundaries.
        std::vector<uint16_t> reference;
        for (size_t workers : {1,2,4,8}) {
            ThreadPool pool(workers);
            EntityAiScenarios::Scene scene(assets,EntityAiScenarios::PresentationMode::Unset);
            auto& w=scene.world;
            w.setThreadPool(&pool);
            rule(w,GameRuleId::RandomTickSpeed,GameRuleValue::integer(4096));
            for(int x=-16;x<16;++x) {
                w.setBlock(x,1,0,farmlandForMoisture(7));
                w.setBlock(x,2,0,BlockId::WHEAT_0);
                WorldRuntimeFixture::chunk(w, World::worldToChunkX(x),0)->setSkyLight((x+16)%16,3,0,15);
            }
            std::vector<uint16_t> states;
            // A second session may change worlds while a sampling job is pending.
            auto unrelated=std::make_unique<WorldRuntime>();
            for(uint64_t tick=1;tick<=16;++tick) {
                if(workers==4)unrelated->resetForNewSeed(1729+tick,WorldType::Superflat);
                while(!w.ticks.stepRandomTicks({{0,1,0}},tick,true,workers==1?37:16384)) {}
                for(int x=-16;x<16;++x)states.push_back(static_cast<uint16_t>(w.getBlock(x,2,0)));
            }
            if (reference.empty())reference=states;
            else check(reference==states,"worker count changed random tick results");
            w.setThreadPool(nullptr);
        }
    }
    {
        const int previous=Config::RENDER_DISTANCE;
        auto world=std::make_unique<WorldRuntime>();
        std::vector<std::pair<int,int>> expected;
        for(int render:{1,4,2}) {
            Config::RENDER_DISTANCE=render;
            world->streaming.update({-.5,1,-.5},256,{},2);
            std::vector<std::pair<int,int>> active;
            for(const auto* chunk:world->getSimulationChunks())
                active.emplace_back(chunk->cx,chunk->cz);
            check(active.size()==13 && std::is_sorted(active.begin(),active.end()),
                  "simulation disk at negative coordinates incomplete");
            if(expected.empty())expected=active;
            else check(active==expected,"render distance changed simulation disk");
        }
        Config::RENDER_DISTANCE=4;
        auto* edge=WorldRuntimeFixture::chunk(*world, 0,-1);
        edge->generated=true;
        edge->lifecycle=Chunk::LifecycleState::Renderable;
        world->setBlock(3,30,-5,BlockId::SAND);
        auto step=[&] {
            while(!world->ticks.tickInteractiveBlocks([](const auto&){return false;},{})) {}
        };
        step();
        world->streaming.update({-32.5,1,-.5},256,{},2);
        for(int i=0;i<8;++i)step();
        check(world->takeFallingBlocks().empty() && world->getLoadedBlock(3,30,-5)==BlockId::SAND,
              "visible-only chunk executed gravity outside simulation disk");
        world->streaming.update({-.5,1,-.5},256,{},2);
        step();
        check(world->takeFallingBlocks()==std::vector<glm::ivec3>{{3,30,-5}},
              "returning to simulation disk lost gravity delay");
        auto* west=WorldRuntimeFixture::chunk(*world, -1,-1);
        west->generated=true;
        west->lifecycle=Chunk::LifecycleState::Renderable;
        world->streaming.update({32.5,1,-.5},256,{},2);
        const auto flowing=fluidBlockFromAmount(false,6,false);
        world->setBlock(0,28,-5,flowing);
        for(int tick=1;tick<=20;++tick) {
            step();
            world->ticks.tickFluids(tick);
        }
        check(world->getBlock(0,28,-5)==flowing && world->boundaryWaitCount()==1,
              "flow retreated against a visible but inactive upstream chunk");
        world->streaming.update({-.5,1,-.5},256,{},2);
        for(int tick=21;tick<=50;++tick) {
            step();
            world->ticks.tickFluids(tick);
        }
        check(world->getBlock(0,28,-5)==BlockId::AIR && !world->boundaryWaitCount(),
              "reactivated border did not wake unsupported flow");
        Config::RENDER_DISTANCE=previous;
    }
    {
        const auto folder=root/"capture-retry";
        SaveStore store(folder);
        EntityAiScenarios::Scene scene(assets);
        auto& w=scene.world;
        w.setSaveStore(&store);
        scene.mobs.setSaveStore(&store);
        w.setBlock(4,4,4,BlockId::SAND);
        scene.mobs.spawnItem({15.75,5,4.5},{ItemId::DIAMOND,1,0});
        bool failed=false;
        try {
            captureSimulationCheckpoint(folder,1,[&] {
                w.saves.beginModifiedChunkAutosave();
                while(!w.saves.flushModifiedChunks()){}
                scene.mobs.flushChunkEntities(1000,true);
                throw std::logic_error("injected metadata encode failure");
            });
        } catch(const std::logic_error& e) {
            failed=std::string_view(e.what())=="injected metadata encode failure";
        }
        check(failed && store.loadChunkOverrides(0,0).empty() &&
              store.loadChunkEntities(0,0).empty(),"partial capture escaped");
        while(!w.saves.flushModifiedChunks()){}
        scene.mobs.flushChunkEntities(1000,false);
        std::vector<SavedBlockTick> timers;
        store.loadBlockEntities(0,0,&timers);
        check(!store.loadChunkOverrides(0,0).empty() && !timers.empty() &&
              store.loadChunkEntities(0,0).size()==1,"retry lost a dirty partition");
        scene.presenter.beginTick(scene.mobs);
        const auto origin=scene.presenter.frame().drops.at(0).position;
        scene.mobs.pushPiston({{14.5,5,4},{15.5,6,5},{1,0,0}});
        const auto destination=scene.mobs.entities().at(0).position;
        check(scene.presenter.frame().drops.at(0).position==origin,"partial piston move was presented");
        scene.presenter.setInterpolation(.5);
        scene.presenter.capture(scene.mobs);
        check(scene.presenter.frame().drops.at(0).position==glm::mix(origin,destination,.5) &&
              scene.mobs.entities().at(0).position==destination,"interpolation changed the authority");
        scene.mobs.flushChunkEntities(1000,true);
        const auto moved=store.loadChunkEntities(1,0);
        check(store.loadChunkEntities(0,0).empty() && moved.size()==1 &&
              moved.front().item.id==ItemId::DIAMOND,
              "sparse checkpoint retained an entity in its previous chunk");
        scene.mobs.setSaveStore(nullptr);
        w.setSaveStore(nullptr);
    }
    {
        const int distance=Config::RENDER_DISTANCE;
        Config::RENDER_DISTANCE=0;
        std::vector<uint16_t> reference;
        glm::dvec3 position{};
        std::vector<HostReplay::Frame> frames;
        std::array<std::string,20> commands{};
        commands[6]="/gamerule random_tick_speed 0";
        commands[12]="/gamerule random_tick_speed 3";
        if(!replayDirectory.empty())std::filesystem::create_directories(replayDirectory);
        for(int fps:{15,30,60,144,240,0,1}) {
            ScenarioSession host(root/"replay"/"saves");
            SessionScenario::ensureWorld(host,2167,GameMode::Creative);
            auto& dimension=SessionScenario::runtime(host,host.activeDimension());
            dimension.entities.setNaturalSpawningEnabled(false);
            auto& w=dimension.world;
            const auto start=dimension.ticks;
            const auto spawn=host.playerState().getPosition();
            const int x=World::worldToChunkX(spawn.x)*16+8,z=World::worldToChunkZ(spawn.z)*16+8;
            w.setBlock(x,130,z,BlockId::WATER);
            w.setBlock(x+2,126,z,BlockId::STONE);
            w.setBlock(x+2,131,z,BlockId::SAND);
            host.setLocalControl(true);
            const auto initial=host.cameraAngles();
            host.handleMouseDelta(4,2,.5f,false);
            const auto pressView=host.cameraAngles();
            host.queueSlot(3);
            host.queueGameplayAction(false,ButtonAction::Press);
            host.handleMouseDelta(-6,-2,.5f,false);
            const auto releaseView=host.cameraAngles();
            host.queueGameplayAction(false,ButtonAction::Release);
            check(host.playerState().getYaw()==initial.x && pressView!=releaseView,
                  "camera preview mutated player before input freeze");
            std::vector<ButtonAction> received;
            std::vector<HostReplay::Frame> replay;
            GameSession::Feedback inputFeedback;
            if(fps==1)inputFeedback.simulationSlice=std::chrono::nanoseconds::zero();
            // Only input changes are recorded. Held movement must survive
            // render frames and catch-up ticks until the next recorded edge.
            InputState movement;
            inputFeedback.tickCommitted=[&] {
                const size_t ordinal=replay.size();
                if(ordinal>=commands.size())throw std::runtime_error("extra replay tick");
                const auto speed=ordinal>=6 && ordinal<12?0:3;
                check(w.gameRules().integer(GameRuleId::RandomTickSpeed)==speed,
                      "replay command did not reach its target tick");
                replay.push_back(HostReplay::capture(host,dimension));
                if(replay.size()<commands.size() && !commands[replay.size()].empty())
                    SessionScenario::command(host,commands[replay.size()]);
                if(replay.size()==3 || replay.size()==9) {
                    movement.beginFrame();
                    movement.setVirtual(InputAction::MoveForward,replay.size()==3?.6f:0.f);
                    movement.update({});
                    host.handleMovement(movement,0);
                }
            };
            inputFeedback.gameplayAction=[&](bool use,ButtonAction action) {
                check(!use && host.playerState().selectedSlot()==3 && dimension.ticks==start,
                      "slot or attack assigned to wrong tick");
                const auto expected=action==ButtonAction::Press?pressView:releaseView;
                check(std::abs(std::remainder(host.playerState().getYaw()-expected.x,360.f))<.001f &&
                      host.playerState().getPitch()==expected.y,"click used wrong sampled heading");
                if(action==ButtonAction::Press) host.queueSlot(4);
                received.push_back(action);
            };
            uint64_t previous=0;
            const auto advance=[&](uint64_t end) {
                const auto elapsed=end-previous;
                host.updatePlaying(std::min(.1f,float(RuntimeClock::seconds(elapsed))),nullptr,inputFeedback,true,elapsed);
                previous=end;
            };
            for(int i=1;i<=fps;++i) advance(1000000000ULL*i/fps);
            if(!fps)for(uint64_t end:{210000000,213000000,300000000,650000000,1000000000})advance(end);
            for(int spin=0;spin<8192 && dimension.ticks<start+20;++spin)
                host.updatePlaying(0,nullptr,inputFeedback);
            check(replay.size()==20,"missing host commit callback");
            if(!replayDirectory.empty()) {
                std::ofstream output(replayDirectory/("host-"+std::to_string(fps)+".csv"));
                output<<"tick,command,forward";
                for(const auto name:HostReplay::names)output<<','<<name;
                output<<'\n';
                for(size_t i=0;i<replay.size();++i) {
                    output<<i+1<<','<<commands[i]<<','<<(i>=3 && i<9?"0.6":"0");
                    for(const auto digest:replay[i])output<<','<<digest;
                    output<<'\n';
                }
                output.close();
                check(bool(output),"could not write host replay");
            }
            if(frames.empty())frames=replay;
            else HostReplay::compare(frames,replay,fps);
            check(dimension.ticks==start+20,"lost time or double tick at frame boundary");
            check(received==std::vector<ButtonAction>{ButtonAction::Press,ButtonAction::Release} &&
                  host.playerState().selectedSlot()==4,"quick press/release or next-tick action lost");
            const auto* chunk=WorldRuntimeFixture::chunk(w, World::worldToChunkX(x),World::worldToChunkZ(z));
            std::vector<uint16_t> actual;
            chunk->copyRawBlocks(actual);
            if(reference.empty()) {
                reference=actual;
                position=host.playerState().getPosition();
            } else check(reference==actual && position==host.playerState().getPosition(),
                         "host frame cadence changed blocks or player physics");
            if (fps==60) {
                host.showSimulationStats=true;
                host.simulationDebugKey(Key::F6);
                host.updatePlaying(.25f,nullptr,{});
                check(host.simulationPaused() && dimension.ticks==start+20,"paused host advanced");
                host.simulationDebugKey(Key::F8);
                check(w.simulationTrace().enabled,"trace switch ignored");
                host.simulationDebugKey(Key::F7);
                for (int i=0;i<20;++i) host.updatePlaying(.15f,nullptr,{});
                check(dimension.ticks==start+21,"step advanced more or less than one tick");
                w.setBlock(x,170,z,BlockId::SAND);
                host.simulationDebugKey(Key::F9);
                check(std::filesystem::file_size(root/"replay"/"simulation-events.csv")>40,
                      "event CSV not written");
                std::ifstream pressure(root/"replay"/"simulation-pressure.csv");
                const auto gravityRow=std::to_string(unsigned(host.activeDimension()))+","+
                    std::to_string(dimension.ticks)+",0,"+std::to_string(World::worldToChunkX(x))+","+
                    std::to_string(World::worldToChunkZ(z))+","+std::to_string(unsigned(Redstone::EventKind::Gravity))+",";
                std::string line;
                while(std::getline(pressure,line) && !line.starts_with(gravityRow)) {}
                check(line.starts_with(gravityRow),"scheduler pressure missing queued gravity");
                check(std::filesystem::file_size(root/"replay"/"simulation-timing.csv")>100,
                      "committed tick timings not exported");
                host.simulationDebugKey(Key::F8,KeyModifier::Shift);
                check(w.simulationTrace().region && !w.simulationTrace().position,"chunk filter ignored");
                host.simulationDebugKey(Key::F8,KeyModifier::Control);
                check(w.simulationTrace().position && !w.simulationTrace().region,"position filter ignored");
                host.simulationDebugKey(Key::F6);
                host.updatePlaying(.001f,nullptr,{});
                check(dimension.ticks==start+21,"paused time became catch-up debt");
            }
            host.leaveWorld();
        }
        Config::RENDER_DISTANCE=distance;
    }
    for (int speed : {0,1000}) {
        EntityAiScenarios::Scene scene(assets);
        rule(scene.world,GameRuleId::RandomTickSpeed,GameRuleValue::integer(speed));
        scene.world.setBlock(-1,1,-1,farmlandForMoisture(7));
        scene.world.setBlock(-1,2,-1,BlockId::WHEAT_0);
        WorldRuntimeFixture::chunk(scene.world, -1,-1)->setSkyLight(15,3,15,15);
        for(uint64_t tick=1;tick<=100;++tick) scene.world.ticks.tickSurvival({0,1,0},tick,true);
        const BlockId crop=scene.world.getBlock(-1,2,-1);
        check(speed==0 ? crop==BlockId::WHEAT_0 : crop>BlockId::WHEAT_0,"random tick zero/multiplier or negative section differs");
        rule(scene.world,GameRuleId::RandomTickSpeed,GameRuleValue::integer(INT32_MAX));
        scene.world.ticks.tickSurvival({0,1,0},101,true);
    }
    {
        EntityAiScenarios::Scene scene(assets);
        scene.world.setBlock(0,1,0,BlockId::FIRE); scene.world.setBlock(1,1,0,BlockId::PLANKS);
        rule(scene.world,GameRuleId::FireSpreadRadiusAroundPlayer,GameRuleValue::integer(0));
        WeatherSystem weather; weather.reset(42);
        for(uint64_t tick=1;tick<=200;++tick)scene.world.ticks.tickWeather(weather,true,tick);
        check(scene.world.getBlock(0,1,0)==BlockId::FIRE && scene.world.getBlock(1,1,0)==BlockId::PLANKS,"zero fire radius still ticks fire");
        rule(scene.world,GameRuleId::FireSpreadRadiusAroundPlayer,GameRuleValue::integer(1));
        scene.world.ticks.tickSurvival({1000,1,0},201,false);
        for(uint64_t tick=201;tick<=400;++tick)scene.world.ticks.tickWeather(weather,true,tick);
        check(scene.world.getBlock(0,1,0)==BlockId::FIRE,"distant fire still ages");
        rule(scene.world,GameRuleId::FireSpreadRadiusAroundPlayer,GameRuleValue::integer(-1));
        for(uint64_t tick=401;tick<=800;++tick)scene.world.ticks.tickWeather(weather,true,tick);
        check(scene.world.getBlock(0,1,0)!=BlockId::FIRE || scene.world.getBlock(1,1,0)!=BlockId::PLANKS,"unlimited fire fails to resume");
    }
    std::filesystem::remove_all(root);
    std::cout<<"GameRule integration tests passed\n";
    return 0;
}
}
