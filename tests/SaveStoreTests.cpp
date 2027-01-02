#include "TestSupport.h"
#include "HeavenContentFixture.h"
#include "plugins/ContentQueries.h"
#include "game/SaveStore.h"
#include "game/SimulationCheckpoint.h"
#include "entity/EntityLogic.h"
#include "game/EntityTransferJournal.h"
#include "Config.h"
#include "world/WorldGenContext.h"

#include <algorithm>
#include <array>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <future>
#include <iostream>
#include <iterator>
#include <vector>

namespace {

void require(bool condition, const char* message) {
    if (!condition) {
        std::cerr << "FAILED: " << message << '\n';
        std::exit(1);
    }
}

uint64_t payloadChecksum(const std::vector<uint8_t>& bytes, size_t offset) {
    uint64_t hash = 1469598103934665603ULL;
    for (size_t i = offset; i < bytes.size(); ++i) {
        hash ^= bytes[i];
        hash *= 1099511628211ULL;
    }
    return hash;
}

std::vector<uint8_t> readBytes(const std::filesystem::path& path) {
    std::ifstream input(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(input), {}};
}

void writeLittleEndian(std::vector<uint8_t>& bytes, size_t offset,
                       uint64_t value, size_t width) {
    for (size_t i = 0; i < width; ++i) {
        bytes[offset + i] = static_cast<uint8_t>(value & 0xffU);
        value >>= 8;
    }
}


void transferJournalTests(const std::filesystem::path& root) {
    using namespace EntityTransferJournal;
    WorldMetadata metadata;metadata.displayName="Transfer";metadata.seed=7;metadata.generationVersion=WorldGenContext::GENERATION_VERSION;
    SaveStore(root).saveMetadata(metadata);
    SaveStore(root).indexNetherPortal({-16,64,0});SaveStore(root).indexNetherPortal({16,64,0});SaveStore(root).indexNetherPortal({0,90,0});
    SaveStore(root).indexNetherPortal({-16,64,0});
    const auto portals=SaveStore(root).netherPortalsNear({0,64,0},16);
    require(portals.size()==3&&portals[0]==glm::ivec3(-16,64,0)&&portals[1]==glm::ivec3(16,64,0),"portal index negative coordinates, duplicate and 3D tie ordering");
    require(SaveStore(root).netherPortalsNear({0,64,0},15).size()==1,"portal index search radius boundary");
    WorldMetadata::PersistedEntity item;item.type=0;item.health=1;item.position={.5,1,.5};item.item={ItemId::GOLD_INGOT,2,0};
    WorldMetadata::PersistedEntity resident;resident.type=1;resident.health=10;resident.position={-1.5,1,-1.5};
    SaveStore(root).saveChunkEntities(0,0,{item});SaveStore(directory(root,DimensionId::Nether)).saveChunkEntities(-1,-1,{resident});
    auto moved=item;moved.position={-.5,1,-.5};
    Partition source{DimensionId::Overworld,0,0,{}};
    Partition target{DimensionId::Nether,-1,-1,{resident,moved}};
    prepare(root,source,target);
    const auto publishedManifest=readBytes(pending(root)/"manifest");
    bool pendingRefused=false;try{prepare(root,source,target);}catch(const std::exception&){pendingRefused=true;}
    require(pendingRefused&&readBytes(pending(root)/"manifest")==publishedManifest,
            "publication must not replace an outstanding entity transfer");
    require(SaveStore(root).loadChunkEntities(0,0).size()==1,"journal prepare leaves source before-image intact");
    SaveStore(root).saveChunkEntities(0,0,{}); // Simulate interruption after only the first replacement.
    require(recover(root),"published journal recovered");
    require(SaveStore(root).loadChunkEntities(0,0).empty(),"recovery removes source exactly once");
    const auto restored=SaveStore(directory(root,DimensionId::Nether)).loadChunkEntities(-1,-1);
    require(restored.size()==2 && restored[1].item.count==2,"recovery preserves resident and transferred item");
    const auto before=readBytes(directory(root,DimensionId::Nether)/"entities/e.-1.-1.bin");
    require(!recover(root)&&readBytes(directory(root,DimensionId::Nether)/"entities/e.-1.-1.bin")==before,"recovery replay is idempotent");
    prepare(root,source,target);
    {std::ofstream damaged(pending(root)/"target/entities/e.-1.-1.bin",std::ios::binary|std::ios::trunc);damaged<<"truncated";}
    bool refused=false;try{recover(root);}catch(const std::exception&){refused=true;}
    require(refused && SaveStore(root).loadChunkEntities(0,0).empty() && readBytes(directory(root,DimensionId::Nether)/"entities/e.-1.-1.bin")==before,"invalid after-image refuses before either partition is written");
    std::filesystem::remove_all(pending(root));
}

}

int main() try {
    installHeavenFixture();
    const auto root = std::filesystem::temp_directory_path() /
        ("minecraftc-save-test-" + std::to_string(
            static_cast<unsigned long long>(std::rand())));
    std::filesystem::remove_all(root);

    try {
        transferJournalTests(root/"transfer-world");
        SaveStore store(root / "negative-coordinates");
        WorldMetadata source;
        source.displayName = "Survival Test";
        source.seed = 0xFEDCBA9876543210ULL;
        source.generationVersion = WorldGenContext::GENERATION_VERSION;
        source.gameMode = GameMode::Survival;
        source.difficulty = Difficulty::Hard;
        source.worldType = WorldType::Superflat;
        source.cheatsEnabled = true;
        source.worldTicks = 123456;
        source.weather = {true, true, 18000, 7200, 42};
        source.playerPosition = {-1000000.125, 63.0, 1000000.375};
        source.worldSpawn = {-3, 70, 9};
        source.bedSpawn = glm::ivec3{-33, 66, -18};
        source.health = 7.5f;
        source.hunger = 11;
        source.saturation = 2.5f;
        source.exhaustion = 3.25f;
        source.foodTickTimer = 73;
        source.experience.addPoints(1537);
        source.inventory.slot(0) = {ItemId::IRON_PICKAXE, 1, 42};
        source.inventory.slot(9) = {ItemId::COAL, 37, 0};
        source.inventory.slot(10) = {ItemId::LIMESTONE, 23, 0};
        source.inventory.slot(11) = {ItemId::BLACK_WOOL, 64, 0};
        source.inventory.slot(12) = {ItemId::BONE_MEAL, 17, 0};
        source.inventory.slot(13) = {ItemId::FISHING_ROD, 1, 63};
        source.inventory.slot(14) = {ItemId::RAW_COD, 64, 0};
        source.inventory.slot(15) = {ItemId::RAW_SALMON, 12, 0};
        source.inventory.slot(16) = {ItemId::COOKED_COD, 32, 0};
        source.inventory.slot(17) = {ItemId::COOKED_SALMON, 7, 0};
        source.inventory.armor()[1] = {ItemId::IRON_CHESTPLATE, 1, 12};
        source.inventory.offhand() = {ItemId::SHIELD, 1, 4};
        source.entities.push_back({
            5, {-20.0f, 64.0f, 8.0f}, {0.1f, 0.0f, 0.2f},
            12.0f, 34.0f, {}, 98765, 0, 0.0f, {}
        });
        // PrimedTnt (EntityType value 10) must load without tripping the
        // entity-type validation in readEntity().
        source.entities.push_back({
            10, {3.0f, 64.0f, -7.0f}, {0.0f, 0.2f, 0.0f},
            1.0f, 2.5f, {}, 424242, 0, 0.0f, {}
        });
        WorldMetadata::PersistedEntity villager;
        villager.type = 11;
        villager.position = {8.5, 70.0, -4.5};
        villager.health = 20.0f;
        villager.villager.profession = VillagerProfession::Toolsmith;
        villager.villager.level = 4;
        villager.villager.experience = 188;
        villager.villager.offerSeed = 998877;
        villager.villager.uses = {{1, 2, 3, 4, 5}};
        villager.villager.hasBed = true;
        villager.villager.claimedBed = {7, 70, -4};
        villager.villager.hasWorkstation = true;
        villager.villager.claimedWorkstation = {9, 70, -4};
        villager.villager.professionLocked = true;
        villager.villager.lastRestockDay = 12;
        villager.villager.restocksToday = 2;
        villager.villager.food[0]={ItemId::BREAD,6,0};
        villager.villager.growthSeconds=1200;
        villager.villager.breedingCooldown=123;
        villager.villager.defenseCooldown=456;
        villager.villager.reputation=-35;
        villager.villager.demand[2]=25;
        villager.villager.reputationDay=7;
        villager.villager.tradesToday=3;
        source.entities.push_back(villager);
        source.activeDimension = DimensionId::Heaven;
        source.overworldDayPhase = 0.37f;
        source.heaven.playerPosition = {12.5, 144.0, -8.5};
        source.heaven.safePosition = {12, 144, -9};
        source.heaven.hasSafePosition = true;
        source.heaven.worldTicks = 987654;
        source.heaven.dayPhase = 0.81f;

        source.dayNightDurationSeconds = 180;
        source.gameRules.set(GameRuleId::KeepInventory, GameRuleValue::boolean(true));
        source.gameRules.set(GameRuleId::RandomTickSpeed, GameRuleValue::integer(17));
        source.gameRules.set(GameRuleId::Raids, GameRuleValue::boolean(false));
        source.gameRules.unknown.push_back({"future:sample", GameRuleValue::integer(-123)});
        source.hostSimulation.velocity={2.5f,-4.5f,1.25f};
        source.hostSimulation.portalInside=12.5;
        source.hostSimulation.immunity=.25f;
        source.hostSimulation.fishing.phase=3;
        source.hostSimulation.fishing.slot=4;
        source.hostSimulation.fishing.approachDuration=1.5f;
        source.hostSimulation.fishing.random=12345678901234ULL;
        source.dimensions[0].schedulerSequence=8000000000ULL;
        source.dimensions[0].population={123,456,9,12,3.95f,.95f,3.5f,.75f,.05f};
        store.saveMetadata(source);
        require(store.exists(), "metadata file is created");
        const auto loaded = store.loadMetadata();
        require(loaded.dimensions.at(0).schedulerSequence==8000000000ULL,"scheduler high water lost");
        require(loaded.dimensions.at(0).population==source.dimensions.at(0).population,
                "dimension population state lost");
        auto invalidPopulation=source;
        invalidPopulation.dimensions[0].population.experienceRandom=0;
        bool refusedPopulation=false;
        try {store.saveMetadata(invalidPopulation);}catch(const std::runtime_error&){refusedPopulation=true;}
        require(refusedPopulation && store.loadMetadata().dimensions.at(0).population==source.dimensions.at(0).population,
                "invalid population RNG replaced the snapshot");
        require(loaded.hostSimulation.velocity==source.hostSimulation.velocity &&
            loaded.hostSimulation.portalInside==12.5 && loaded.hostSimulation.immunity==.25f &&
            loaded.hostSimulation.fishing.phase==3 && loaded.hostSimulation.fishing.slot==4 &&
            loaded.hostSimulation.fishing.approachDuration==1.5f &&
            loaded.hostSimulation.fishing.random==12345678901234ULL,"host continuation state roundtrip");
        auto invalidHost=source;
        invalidHost.hostSimulation.fishing.phase=255;
        bool invalidHostRejected=false;
        try { store.saveMetadata(invalidHost); }
        catch(const std::runtime_error&) { invalidHostRejected=true; }
        require(invalidHostRejected && store.loadMetadata().hostSimulation.fishing.phase==3,
            "invalid host continuation replaced a valid save");
        require(loaded.displayName == source.displayName, "world name round trips");
        require(loaded.gameRules.boolean(GameRuleId::KeepInventory) &&
                loaded.gameRules.integer(GameRuleId::RandomTickSpeed) == 17 &&
                !loaded.gameRules.boolean(GameRuleId::Raids) && loaded.gameRules.unknown.size() == 1 &&
                loaded.gameRules.unknown[0].name == "future:sample" && loaded.gameRules.unknown[0].value.number == -123,
                "typed rules and unknown IDs survive v15 round trip");
        require(loaded.dayNightDurationSeconds == 180, "world duration round trips in seconds");
        require(loaded.seed == source.seed, "64-bit seed round trips");
        require(loaded.gameMode == GameMode::Survival &&
                loaded.difficulty == Difficulty::Hard,
                "game rules round trip");
        require(loaded.worldType == WorldType::Superflat,
                "world type round trips");
        require(loaded.cheatsEnabled, "cheat option round trips");
        require(loaded.weather.raining && loaded.weather.thundering &&
                loaded.weather.rainTicks == 18000 &&
                loaded.weather.thunderTicks == 7200 &&
                loaded.weather.sequence == 42,
                "weather state round trips");
        require(loaded.playerPosition == source.playerPosition,
                "negative player position round trips");
        require(loaded.bedSpawn == source.bedSpawn, "bed spawn round trips");
        require(loaded.inventory.slot(0).id == ItemId::IRON_PICKAXE &&
                loaded.inventory.slot(0).damage == 42,
                "durable inventory item round trips");
        require(loaded.inventory.slot(13).id == ItemId::FISHING_ROD &&
                loaded.inventory.slot(13).damage == 63 &&
                loaded.inventory.slot(14).id == ItemId::RAW_COD && loaded.inventory.slot(14).count == 64 &&
                loaded.inventory.slot(15).id == ItemId::RAW_SALMON &&
                loaded.inventory.slot(16).id == ItemId::COOKED_COD &&
                loaded.inventory.slot(17).id == ItemId::COOKED_SALMON,
                "appended fishing items and rod wear round trip without a format change");
        require(loaded.inventory.offhand().id == ItemId::SHIELD,
                "offhand round trips");
        require(loaded.foodTickTimer == source.foodTickTimer,
                "food tick timer round trips in v11");
        require(loaded.inventory.slot(10).id == ItemId::LIMESTONE &&
                loaded.inventory.slot(10).count == 23,
                "appended natural material item round trips");
        require(loaded.entities.size() == 3 &&
                loaded.entities[0].position == source.entities[0].position &&
                loaded.entities[1].type == 10 &&
                loaded.entities[1].position == source.entities[1].position &&
                loaded.entities[2].villager.profession ==
                    VillagerProfession::Toolsmith &&
                loaded.entities[2].villager.uses[4] == 5 &&
                loaded.entities[2].villager.claimedBed == glm::ivec3(7,70,-4) &&
                loaded.entities[2].villager.professionLocked &&
                loaded.entities[2].villager.restocksToday == 2,
                "persistent entities round trip");
        require(store.loadMetadata().inventory.slot(11).id == ItemId::BLACK_WOOL &&
                store.loadMetadata().inventory.slot(11).count == 64 &&
                store.loadMetadata().inventory.slot(12).id == ItemId::BONE_MEAL,
                "new block items and materials survive metadata round trip");
        require(loaded.entities[2].villager.food[0].count==6 &&
            loaded.entities[2].villager.growthSeconds==1200 &&
            loaded.entities[2].villager.breedingCooldown==123 &&
            loaded.entities[2].villager.defenseCooldown==456 &&
            loaded.entities[2].villager.reputation==-35 && loaded.entities[2].villager.demand[2]==25,
            "v17 villager lifecycle fields failed metadata roundtrip");
        store.saveChunkEntities(6,-9,{source.entities[2]});
        const auto chunkVillagers=store.loadChunkEntities(6,-9);
        require(chunkVillagers.size()==1 && chunkVillagers[0].villager.growthSeconds==1200 &&
            chunkVillagers[0].villager.food[0].count==6 && chunkVillagers[0].villager.reputation==-35,
            "v17 villager lifecycle fields failed chunk roundtrip");
        for(uint32_t version=2;version<SAVE_FORMAT_VERSION;++version) {
            const auto dir=root/"old-format";
            std::filesystem::create_directories(dir);
            auto bytes=readBytes(store.worldDirectory()/"level.bin");
            writeLittleEndian(bytes,8,version,4);
            std::ofstream file(dir/"level.bin",std::ios::binary|std::ios::trunc);
            file.write(reinterpret_cast<const char*>(bytes.data()),bytes.size());file.close();
            const auto before=std::filesystem::last_write_time(dir/"level.bin");
            for(bool inspect:{true,false}) {
                bool refused=false;
                try{(void)SaveStore(dir).loadMetadata(inspect);}catch(const std::runtime_error&){refused=true;}
                require(refused && std::filesystem::last_write_time(dir/"level.bin")==before && readBytes(dir/"level.bin")==bytes,"legacy world must be refused untouched");
            }
        }
        {
            const auto folder=root/"checkpoint";
            SaveStore snapshot(folder);
            auto state=source;
            snapshot.saveMetadata(state);
            const auto oldTick=state.worldTicks;
            ++state.worldTicks;
            const auto encode=[&] {
                snapshot.saveChunkOverrides(2,-3,{{42,BlockId::FLOWING_WATER_3}});
                snapshot.saveMetadata(state);
            };
            bool refusedEncoding=false;
            try {
                captureSimulationCheckpoint(folder,state.worldTicks,encode,
                    [](size_t,const auto& prepare) {
                        prepare(0);
                        throw std::runtime_error("injected encoder failure");
                    });
            } catch(const std::runtime_error& e) {
                refusedEncoding=std::string_view(e.what())=="injected encoder failure";
            }
            require(refusedEncoding && snapshot.loadMetadata().worldTicks==oldTick &&
                    !std::filesystem::exists(folder/".tick-commit"),"failed encoding became visible");
            auto save=captureSimulationCheckpoint(folder,state.worldTicks,encode,
                [](size_t count,const auto& prepare) {
                    while(count)prepare(--count);
                });
            state.worldTicks+=100;
            require(!save() && snapshot.loadMetadata().worldTicks==oldTick &&
                snapshot.loadChunkOverrides(2,-3).empty(),"uncommitted snapshot leaked");
            require(!save() && snapshot.loadMetadata().worldTicks==oldTick,"staging published too early");
            // Interrupt after the manifest is durable but before any publication.
            const auto staged=folder/"chunks"/"c.2.-3.bin.tick-stage";
            const auto backup=folder/"suspended";
            std::filesystem::rename(staged,backup);
            bool refused=false;
            try {save();} catch(const std::exception&) {refused=true;}
            require(refused && std::filesystem::exists(folder/".tick-commit"),"incomplete checkpoint accepted");
            save={};
            std::filesystem::rename(backup,staged);
            // Simulate a crash after the first rename. An already published
            // file must be verified just as strictly as a staged partition.
            const auto partition=folder/"chunks"/"c.2.-3.bin";
            std::filesystem::rename(staged,partition);
            const auto stagedLevel=folder/"level.bin.tick-stage";
            std::filesystem::copy_file(stagedLevel,backup);
            {
                std::ofstream corrupt(stagedLevel,std::ios::binary|std::ios::trunc);
                corrupt<<"invalid";
            }
            refused=false;
            try { (void)snapshot.loadMetadata(); }catch(const std::exception&){refused=true;}
            require(refused && std::filesystem::exists(folder/".tick-commit") &&
                    std::filesystem::exists(partition),"partial checkpoint accepted a corrupt staged level");
            std::filesystem::copy_file(backup,stagedLevel,std::filesystem::copy_options::overwrite_existing);
            require(snapshot.loadMetadata().worldTicks==oldTick+1 &&
                snapshot.loadChunkOverrides(2,-3).at(0).block==BlockId::FLOWING_WATER_3 &&
                !std::filesystem::exists(folder/".tick-commit"),"interrupted checkpoint recovery");
            // Abandon a later snapshot before publishing its manifest.
            auto abandoned=captureSimulationCheckpoint(folder,state.worldTicks,[&] {
                snapshot.saveChunkOverrides(2,-3,{{42,BlockId::STONE}});
                snapshot.saveMetadata(state);
            });
            require(!abandoned(),"first staged partition published without manifest");
            abandoned={};
            require(snapshot.loadMetadata().worldTicks==oldTick+1 &&
                    snapshot.loadChunkOverrides(2,-3).at(0).block==BlockId::FLOWING_WATER_3,
                    "abandoned staging changed committed world");
            auto next=captureSimulationCheckpoint(folder,state.worldTicks,encode);
            while(!next()){}
            require(snapshot.loadMetadata().worldTicks==state.worldTicks &&
                    !std::filesystem::exists(staged),"retry did not replace abandoned staging");
        }
        {
            const auto folder=root/"background-checkpoint";
            SaveStore snapshot(folder);
            auto state=source;
            snapshot.saveMetadata(state);
            ++state.worldTicks;
            auto publish=captureSimulationCheckpoint(folder,state.worldTicks,[&] {
                for (int x=0;x<32;++x)
                    snapshot.saveChunkOverrides(x,-3,{{42,BlockId::STONE}});
                snapshot.saveMetadata(state);
            });
            require(!publish(), "batch published in one staging step");
            auto worker=std::async(std::launch::async,[publish] {
                while (!publish()) {}
            });
            snapshot.saveChunkOverrides(0,-3,{{42,BlockId::FLOWING_WATER_3}});
            worker.get();
            require(snapshot.loadMetadata().worldTicks==state.worldTicks &&
                    snapshot.loadChunkOverrides(0,-3).at(0).block==BlockId::FLOWING_WATER_3 &&
                    snapshot.loadChunkOverrides(31,-3).at(0).block==BlockId::STONE &&
                    !std::filesystem::exists(folder/".tick-commit"),
                    "background checkpoint overwrote a newer eviction or skipped a partition");
        }
        // Reopen after each possible prefix of the publication renames,
        // including a crash just before deleting the durable manifest.
        for (int published=0;published<=3;++published) {
            const auto folder=root/("checkpoint-publish-"+std::to_string(published));
            SaveStore snapshot(folder);
            auto state=source;
            snapshot.saveMetadata(state);
            ++state.worldTicks;
            auto writer=captureSimulationCheckpoint(folder,state.worldTicks,[&] {
                snapshot.saveChunkOverrides(-1,0,{{9,BlockId::STONE}});
                snapshot.saveChunkOverrides(1,0,{{8,BlockId::SAND}});
                snapshot.saveMetadata(state);
            });
            for(int n=0;n<3;++n)require(!writer(),"premature publication");
            const std::filesystem::path targets[]={"chunks/c.-1.0.bin","chunks/c.1.0.bin","level.bin"};
            const auto staged=[&](int i) {
                auto path=folder/targets[i];
                path+=".tick-stage";
                return path;
            };
            // Force preflight to stop after publishing the manifest.
            std::filesystem::rename(staged(0),folder/"held");
            bool interrupted=false;
            try {writer();} catch(const std::exception&) {interrupted=true;}
            writer={};
            require(interrupted && std::filesystem::exists(folder/".tick-commit"),"missing durable manifest");
            std::filesystem::rename(folder/"held",staged(0));
            for(int i=0;i<published;++i) {
                if(i==2)std::filesystem::rename(folder/targets[i],folder/"previous-level");
                std::filesystem::rename(staged(i),folder/targets[i]);
            }
            for(int reopen=0;reopen<2;++reopen) {
                SaveStore recovered(folder);
                require(recovered.loadMetadata().worldTicks==state.worldTicks &&
                        recovered.loadChunkOverrides(-1,0).at(0).block==BlockId::STONE &&
                        recovered.loadChunkOverrides(1,0).at(0).block==BlockId::SAND &&
                        !std::filesystem::exists(folder/".tick-commit"),"non-idempotent checkpoint recovery");
                for(int i=0;i<3;++i)require(!std::filesystem::exists(staged(i)),"unpublished partition");
            }
        }
        // Interrupt each durable write in a three-partition transaction.
        // Blocking only the temporary file leaves the previous commit readable.
        for (int fault=0;fault<4;++fault) {
            const auto folder=root/("checkpoint-write-"+std::to_string(fault));
            SaveStore snapshot(folder);
            auto state=source;
            snapshot.saveMetadata(state);
            const auto oldTick=state.worldTicks++;
            auto writer=captureSimulationCheckpoint(folder,state.worldTicks,[&] {
                snapshot.saveChunkOverrides(-1,0,{{9,BlockId::STONE}});
                snapshot.saveChunkOverrides(1,0,{{8,BlockId::SAND}});
                snapshot.saveMetadata(state);
            });
            const std::filesystem::path targets[]={
                "chunks/c.-1.0.bin.tick-stage.tmp","chunks/c.1.0.bin.tick-stage.tmp",
                "level.bin.tick-stage.tmp",".tick-commit.tmp"};
            const auto blocked=folder/targets[fault];
            std::filesystem::create_directories(blocked);
            for(int n=0;n<fault;++n)require(!writer(),"writer published before fault");
            bool failed=false;
            try {writer();} catch(const std::exception&) {failed=true;}
            require(failed && !std::filesystem::exists(folder/".tick-commit") &&
                    snapshot.loadMetadata().worldTicks==oldTick &&
                    snapshot.loadChunkOverrides(-1,0).empty() && snapshot.loadChunkOverrides(1,0).empty(),
                    "failed write exposed an incomplete commit");
            std::filesystem::remove(blocked);
            while(!writer()) {}
            require(snapshot.loadMetadata().worldTicks==oldTick+1 &&
                    snapshot.loadChunkOverrides(-1,0).at(0).block==BlockId::STONE &&
                    snapshot.loadChunkOverrides(1,0).at(0).block==BlockId::SAND,
                    "retry after failed durable write lost a partition");
        }
        store.saveChunkEntityPopulationVersion(-3, 9, 1);
        require(store.loadChunkEntityPopulationVersion(-3, 9) == 1 &&
                store.loadChunkEntityPopulationVersion(-3, 8) == 0,
                "chunk entity population version did not round trip safely");
        const ChunkLoadBundle populationBundle =
            store.loadChunkLoadBundle(-3, 9, 12345);
        require(populationBundle.entityPopulationVersion == 1,
                "async chunk bundle omitted the entity population version");
        require(loaded.activeDimension == DimensionId::Heaven &&
                std::abs(loaded.overworldDayPhase - 0.37f) < 0.0001f &&
                loaded.heaven.playerPosition == source.heaven.playerPosition &&
                loaded.heaven.safePosition == source.heaven.safePosition &&
                loaded.heaven.hasSafePosition &&
                loaded.heaven.worldTicks == source.heaven.worldTicks &&
                std::abs(loaded.heaven.dayPhase - source.heaven.dayPhase) < 0.0001f,
                "independent dimension state round trips");

        WorldMetadata naturalInventory = source;
        for (uint16_t raw = 209; raw <= 232; ++raw)
            naturalInventory.inventory.slot(raw-209) = {static_cast<ItemId>(raw),64,0};
        store.saveMetadata(naturalInventory);
        const auto naturalRoundTrip = store.loadMetadata();
        for (uint16_t raw = 209; raw <= 232; ++raw)
            require(naturalRoundTrip.inventory.slot(raw-209).id == static_cast<ItemId>(raw) &&
                    naturalRoundTrip.inventory.slot(raw-209).count == 64,
                    "all appended natural item IDs survive metadata serialization");

        WorldMetadata ecologyInventory = source;
        for (uint16_t raw=233; raw<=260; ++raw)
            ecologyInventory.inventory.slot(raw-233) = {static_cast<ItemId>(raw),64,0};
        store.saveMetadata(ecologyInventory);
        const auto ecologyRoundTrip = store.loadMetadata();
        for (uint16_t raw=233; raw<=260; ++raw)
            require(ecologyRoundTrip.inventory.slot(raw-233).id == static_cast<ItemId>(raw) &&
                    ecologyRoundTrip.inventory.slot(raw-233).count == 64,
                    "v16 item IDs above 255 survive serialization");

        WorldMetadata heavenInventory=source;
        for (uint16_t raw=261; raw<=281; ++raw)
            heavenInventory.inventory.slot(raw-261)={static_cast<ItemId>(raw),64,0};
        store.saveMetadata(heavenInventory);
        const auto heavenRoundTrip=store.loadMetadata();
        for (uint16_t raw=261; raw<=281; ++raw)
            require(heavenRoundTrip.inventory.slot(raw-261).id==static_cast<ItemId>(raw),
                    "Heaven resource and food IDs survive metadata serialization");
        const auto invalidDirectory=root/"invalid-duration";
        WorldMetadata invalidDuration = source;
        invalidDuration.dayNightDurationSeconds = 0;
        SaveStore(invalidDirectory).saveMetadata(invalidDuration);
        bool invalidDurationRejected = false;
        try { (void)SaveStore(invalidDirectory).loadMetadata(true); }
        catch (const std::exception&) { invalidDurationRejected = true; }
        require(invalidDurationRejected, "zero saved duration is rejected");

        const auto corruptDirectory = root / "corrupt-rules";
        SaveStore(corruptDirectory).saveMetadata(source);
        const auto ruleBytes = readBytes(corruptDirectory / "level.bin");
        const std::string firstName = "minecraft:advance_time";
        const size_t first = static_cast<size_t>(std::search(ruleBytes.begin(),ruleBytes.end(),firstName.begin(),firstName.end())-ruleBytes.begin());
        auto rejectRules = [&](std::vector<uint8_t> bytes) {
            writeLittleEndian(bytes,12,bytes.size()-24,4);
            writeLittleEndian(bytes,16,payloadChecksum(bytes,24),8);
            std::ofstream output(corruptDirectory / "level.bin",std::ios::binary|std::ios::trunc);
            output.write(reinterpret_cast<const char*>(bytes.data()),bytes.size()); output.close();
            bool failed=false; try { (void)SaveStore(corruptDirectory).loadMetadata(true); } catch (const std::exception&) { failed=true; }
            require(failed,"malformed typed rule table rejected");
        };
        auto changed = ruleBytes; changed[first+firstName.size()]=9; rejectRules(changed);
        changed=ruleBytes; writeLittleEndian(changed,first+firstName.size()+1,2,4); rejectRules(changed);
        changed=ruleBytes; writeLittleEndian(changed,first-6,1025,4); rejectRules(changed);
        changed=ruleBytes; changed.pop_back(); rejectRules(changed);
        changed=ruleBytes;
        const size_t originalCount = 60;
        writeLittleEndian(changed,first-6,originalCount+1,4);
        changed.insert(changed.end(),ruleBytes.begin()+static_cast<std::ptrdiff_t>(first-2),
            ruleBytes.begin()+static_cast<std::ptrdiff_t>(first+firstName.size()+5));
        rejectRules(changed);
        WorldMetadata replacement = source;
        replacement.worldTicks += 1;
        store.saveMetadata(replacement);
        require(store.loadMetadata().worldTicks == replacement.worldTicks,
                "saving again atomically replaces an existing metadata file");

        const auto metadataPath = root / "negative-coordinates" / "level.bin";
        std::array<uint8_t, 59> prefix{};
        {
            std::ifstream file(metadataPath, std::ios::binary);
            file.read(reinterpret_cast<char*>(prefix.data()), prefix.size());
            require(file.gcount() == static_cast<std::streamsize>(prefix.size()),
                    "save prefix is readable");
        }
        require(prefix[8] == SAVE_FORMAT_VERSION && prefix[9] == 0 &&
                prefix[10] == 0 && prefix[11] == 0,
                "save version is encoded as little-endian uint32");
        constexpr std::array<uint8_t, 8> expectedSeed =
            {0x10, 0x32, 0x54, 0x76, 0x98, 0xba, 0xdc, 0xfe};
        require(std::equal(expectedSeed.begin(), expectedSeed.end(), prefix.begin() + 51),
                "64-bit seed is encoded in canonical little-endian order");

        std::vector<BlockOverride> overrides = {
            {0, BlockId::AIR},
            {static_cast<uint32_t>(15 + 15 * 16 +
                Config::worldYToStorageY(319) * 256), BlockId::DIAMOND_ORE},
            {513, BlockId::FARMLAND_7},
            {514, BlockId::ACACIA_SAPLING},
            {515, BlockId::GRANITE},
            {516, BlockId::WHITE_BED_HEAD_EAST},
            {517, BlockId::STONE_BRICKS},
            {518, BlockId::BLACK_WOOL}
        };
        for (uint16_t raw = 201; raw <= 268; ++raw)
            overrides.push_back({static_cast<uint32_t>(520+raw), static_cast<BlockId>(raw)});
        store.saveChunkOverrides(-2, -7, overrides);
        const auto loadedOverrides = store.loadChunkOverrides(-2, -7);
        require(loadedOverrides.size() == 76, "chunk overrides round trip");
        for (size_t i = 8; i < loadedOverrides.size(); ++i)
            require(loadedOverrides[i].block == static_cast<BlockId>(201+i-8),
                    "old and high-ID natural blocks survive serialization");
        require(loadedOverrides[6].block == BlockId::STONE_BRICKS &&
                loadedOverrides[7].block == BlockId::BLACK_WOOL,
                "appended decoration block IDs survive save round trip");
        require(loadedOverrides[0].block == BlockId::AIR,
                "explicit AIR override is preserved");
        require(loadedOverrides[1].localIndex == overrides[1].localIndex,
                "highest local block index is valid");
        require(loadedOverrides[2].block == BlockId::FARMLAND_7 &&
                loadedOverrides[3].block == BlockId::ACACIA_SAPLING,
                "new farming block ids round trip in save format 5");
        require(loadedOverrides[4].block == BlockId::GRANITE,
                "v7 appended natural block id round trips in the current save format");
        require(loadedOverrides[5].block == BlockId::WHITE_BED_HEAD_EAST,
                "appended directional bed state round trips in the current save format");
        require(store.loadChunkOverrides(4, 9).empty(),
                "unmodified chunks have no overrides");

        std::vector<uint16_t> generated(Config::CHUNK_VOLUME,
                                       static_cast<uint16_t>(BlockId::STONE));
        store.saveGeneratedChunk(-2,-7,generated,(WorldGenContext::GENERATION_VERSION << 16));
        require(!store.loadGeneratedChunk(-2,-7,WorldGenContext::CHUNK_CACHE_VERSION) &&
                store.loadChunkOverrides(-2,-7).size() == 76,
                "current generation rejects an obsolete cache revision while retaining overrides");
        generated.front() = static_cast<uint16_t>(BlockId::BEDROCK);
        generated.back() = static_cast<uint16_t>(BlockId::AIR);
        generated[513] = static_cast<uint16_t>(BlockId::BASALT);
        store.saveGeneratedChunk(-2, -7, generated,
                                 WorldGenContext::GENERATION_VERSION);
        const auto loadedGenerated = store.loadGeneratedChunk(
            -2, -7, WorldGenContext::GENERATION_VERSION);
        require(loadedGenerated && *loadedGenerated == generated,
                "pregenerated chunk cache round trips");
        const auto generatedPath = root / "negative-coordinates" /
            "generated" / "g.-2.-7.bin";
        const auto compressedBytes = readBytes(generatedPath);
        require(compressedBytes.size() > 61 && compressedBytes[60] == 1,
                "compressible generated cache selects the RLE codec");
        require(!store.loadGeneratedChunk(
                    -2, -7, WorldGenContext::GENERATION_VERSION + 1),
                "pregenerated chunk cache rejects a different generation version");

        generated[0]=255; generated[1]=256;
        generated[2]=static_cast<uint16_t>(BlockId::HANGING_CLOUD_VINE);
        store.saveGeneratedChunk(-2,-7,generated,WorldGenContext::GENERATION_VERSION);
        require(store.loadGeneratedChunk(-2,-7,WorldGenContext::GENERATION_VERSION)==generated,
                "16-bit RLE preserves IDs at and above byte boundary");
        const auto validWide=readBytes(generatedPath);
        const auto writeWideFixture=[&](std::vector<uint8_t> bytes) {
            writeLittleEndian(bytes,12,static_cast<uint32_t>(bytes.size()-24),4);
            writeLittleEndian(bytes,16,payloadChecksum(bytes,24),8);
            std::ofstream file(generatedPath,std::ios::binary|std::ios::trunc);
            file.write(reinterpret_cast<const char*>(bytes.data()),bytes.size());
        };
        auto invalidWide=validWide;
        writeLittleEndian(invalidWide,67,static_cast<uint16_t>(BlockId::COUNT),2);
        writeWideFixture(invalidWide);
        require(!store.loadGeneratedChunk(-2,-7,WorldGenContext::GENERATION_VERSION),
                "checksummed RLE rejects an out-of-range 16-bit ID");
        invalidWide=validWide;
        writeLittleEndian(invalidWide,65,0,2);
        writeWideFixture(invalidWide);
        require(!store.loadGeneratedChunk(-2,-7,WorldGenContext::GENERATION_VERSION),
                "checksummed RLE rejects zero-length runs");
        invalidWide=validWide;
        invalidWide.pop_back();
        writeLittleEndian(invalidWide,61,static_cast<uint32_t>(invalidWide.size()-65),4);
        writeWideFixture(invalidWide);
        require(!store.loadGeneratedChunk(-2,-7,WorldGenContext::GENERATION_VERSION),
                "checksummed RLE rejects a truncated 16-bit value");
        writeWideFixture(validWide);
        // An incompressible block stream uses the raw fallback marker rather
        // than growing by the codec header and run table.
        std::vector<uint16_t> incompressible(Config::CHUNK_VOLUME);
        for (size_t i = 0; i < incompressible.size(); ++i)
            incompressible[i] = static_cast<uint16_t>(i %
                static_cast<size_t>(BlockId::COUNT));
        store.saveGeneratedChunk(-3, 4, incompressible,
                                 WorldGenContext::GENERATION_VERSION);
        const auto rawFallback = readBytes(root / "negative-coordinates" /
            "generated" / "g.-3.4.bin");
        require(rawFallback.size() > 60 && rawFallback[60] == 0,
                "incompressible generated cache selects raw fallback");
        const auto loadedRawFallback = store.loadGeneratedChunk(
            -3, 4, WorldGenContext::GENERATION_VERSION);
        require(loadedRawFallback && *loadedRawFallback == incompressible,
                "raw fallback cache round trips exactly");
        const auto bundle = store.loadChunkLoadBundle(
            -3, 4, WorldGenContext::GENERATION_VERSION);
        require(bundle.generated && *bundle.generated == incompressible &&
                    bundle.overrides.empty() && bundle.blockEntities.empty() &&
                    bundle.entities.empty(),
                "chunk load bundle publishes all cache partitions together");
        {
            std::fstream file(generatedPath,
                              std::ios::binary | std::ios::in | std::ios::out);
            file.seekp(-1, std::ios::end);
            const char corrupt = '\x7f';
            file.write(&corrupt, 1);
        }
        require(!store.loadGeneratedChunk(
                    -2, -7, WorldGenContext::GENERATION_VERSION),
                "corrupt pregenerated chunk cache falls back to generation");

        PersistedBlockEntity chest;
        chest.localIndex = 513;
        chest.value.type = BlockEntityType::Chest;
        chest.value.chest[0] = {ItemId::DIAMOND, 3, 0};
        PersistedBlockEntity furnace;
        furnace.localIndex = 1027;
        furnace.value.type = BlockEntityType::Furnace;
        furnace.value.input = {ItemId::RAW_IRON, 4, 0};
        furnace.value.fuel = {ItemId::COAL, 2, 0};
        furnace.value.output = {ItemId::IRON_INGOT, 1, 0};
        furnace.value.burnRemaining = 900;
        furnace.value.burnTotal = 1600;
        furnace.value.cookProgress = 73;
        PersistedBlockEntity timed;
        timed.localIndex=51;
        timed.value.type=BlockEntityType::Button;
        timed.value.buttonRemaining=9;
        timed.value.timerSequence=7000000001ULL;
        timed.value.timerGeneration=7000000000ULL;
        store.saveBlockEntities(9,-4,{timed});
        const auto buttonClock=store.loadBlockEntities(9,-4).at(0).value;
        require(buttonClock.timerSequence==timed.value.timerSequence &&
                buttonClock.timerGeneration==timed.value.timerGeneration && buttonClock.buttonRemaining==9,
                "button timer identity roundtrip");
        store.saveChunkOverrides(8,-4,{{1,BlockId::LEAVES,true},{2,BlockId::LEAVES,false}});
        const auto leaves=store.loadChunkOverrides(8,-4);
        require(leaves.size()==2 && leaves[0].persistentLeaf && !leaves[1].persistentLeaf,"leaf origin roundtrip");
        store.saveBlockEntities(8,-4,{},{{7,2,BlockId::GRAVEL},{8,4,BlockId::WATER,false,7000000000ULL,188},{8,17,BlockId::STONE,true},{8,6,BlockId::LAVA}});
        const auto queued=store.loadChunkLoadBundle(8,-4,WorldGenContext::GENERATION_VERSION);
        require(queued.ticks.size()==4 && queued.ticks[3].block==BlockId::LAVA && queued.ticks[0].remaining==2 &&
            queued.ticks[1].generation==188 && queued.ticks[1].sequence==7000000000ULL && queued.ticks[1].block==BlockId::WATER && queued.ticks[2].support &&
            queued.ticks[2].remaining==17,"async gravity, fluid and support timers roundtrip");
        bool duplicateRejected=false;
        try { store.saveBlockEntities(8,-4,{},{{8,1,BlockId::WATER},{8,2,BlockId::WATER}}); }
        catch(const std::runtime_error&) { duplicateRejected=true; }
        require(duplicateRejected && store.loadChunkLoadBundle(8,-4,WorldGenContext::GENERATION_VERSION).ticks.size()==4,
                "duplicate event must fail before replacing the partition");
        store.saveBlockEntities(-2, -7, {chest, furnace});
        const auto blockEntities = store.loadBlockEntities(-2, -7);
        require(blockEntities.size() == 2 &&
                blockEntities[0].value.chest[0].id == ItemId::DIAMOND,
                "negative-coordinate chest state round trips");
        require(blockEntities[1].value.cookProgress == 73 &&
                blockEntities[1].value.output.id == ItemId::IRON_INGOT,
                "furnace timers and slots round trip");

        WorldMetadata::PersistedEntity arrow;
        arrow.type = 9;
        arrow.position = {-1000000.25, 70.5, 1000000.75};
        arrow.velocity = {12.0f, -1.0f, 2.0f};
        arrow.health = 1.0f;
        arrow.ageSeconds = 4.5f;
        arrow.flags = 3;
        arrow.projectileDamage = 6.0f;
        arrow.simulation.stuckSeconds=1.25f;
        arrow.simulation.actionCooldown=.4f;
        arrow.simulation.portalCooldown=.9f;
        arrow.simulation.nativeAccumulator=.25f;
        store.saveChunkEntities(-62501, 62500, {arrow});
        const auto chunkEntities = store.loadChunkEntities(-62501, 62500);
        require(chunkEntities.size() == 1 &&
                chunkEntities[0].position == arrow.position &&
                chunkEntities[0].flags == 3 &&
                chunkEntities[0].projectileDamage == 6.0f &&
                chunkEntities[0].simulation.stuckSeconds==1.25f &&
                chunkEntities[0].simulation.actionCooldown==.4f &&
                chunkEntities[0].simulation.portalCooldown==.9f &&
                chunkEntities[0].simulation.nativeAccumulator==.25f,
                "partitioned arrow lost its position or simulation timers");
        for(float invalid:{-1.f,std::numeric_limits<float>::infinity(),std::numeric_limits<float>::quiet_NaN()}) {
            auto corrupt=arrow;
            corrupt.simulation.immunity=invalid;
            bool failed=false;
            try {store.saveChunkEntities(-62501,62500,{corrupt});}
            catch(const std::runtime_error&) {failed=true;}
            require(failed && store.loadChunkEntities(-62501,62500).at(0).simulation.stuckSeconds==1.25f,
                    "invalid simulation timer replaced the valid partition");
        }
        store.saveChunkEntities(-62501, 62500, {});
        require(store.loadChunkEntities(-62501, 62500).empty(),
                "empty entity partition clears stale records");

        {
            std::fstream file(root / "negative-coordinates" / "level.bin",
                              std::ios::binary | std::ios::in | std::ios::out);
            file.seekp(-1, std::ios::end);
            const char corrupt = '\x7f';
            file.write(&corrupt, 1);
        }
        bool rejected = false;
        try {
            (void)store.loadMetadata();
        } catch (const std::runtime_error&) {
            rejected = true;
        }
        require(rejected, "checksum rejects corrupt metadata");
        {
            SaveStore moving(root/"piston-recovery"),recovered(root/"piston-recovered");
            Redstone::PistonMotion motion;motion.id=1;motion.base={-1,210,8};motion.piston.facing=Redstone::Face::East;motion.age=1;
            motion.moves.push_back({{0,210,8},{1,210,8},static_cast<uint16_t>(BlockId::STONE)});
            moving.savePistonMotion(motion);
            SaveStore recoverSource(moving.worldDirectory(),SaveReadPolicy::RecoverPlugins);
            recoverSource.recoverFileTo("pistons/1.dat",recovered.worldDirectory());
            const auto original=moving.loadPistonMotions();
            require(original.size()==1 && original[0].age==1,"Recovery changed the original motion journal");
            require(recovered.loadPistonMotions().empty(),"Recovered motion journal could resurrect completed blocks");
            const auto overrides=recovered.loadChunkOverrides(0,0);
            const auto target=std::find_if(overrides.begin(),overrides.end(),[](const auto& value){return value.localIndex==static_cast<uint32_t>(1+8*16+Config::worldYToStorageY(210)*256);});
            require(target!=overrides.end() && target->block==BlockId::STONE,"Staged recovery lost an in-flight block");
        }
        WorldMetadata enchanted;
        enchanted.generationVersion = WorldGenContext::GENERATION_VERSION;
        enchanted.enchantmentSeed = 0x12345678;
        ItemStack equipment{ItemId::IRON_PICKAXE,1,27};
        equipment.components.enchantments.set(EnchantmentId::Mending,1);
        equipment.components.setCustomName("Restored tool");
        equipment.components.repairCost = 7;
        for (auto& slot : enchanted.heldItems) slot = equipment;
        enchanted.inventory.slot(0) = equipment;
        enchanted.inventory.offhand() = equipment;
        SaveStore equippedStore(root / "enchanted-held-items");
        equippedStore.saveMetadata(enchanted);
        const auto restoredEquipment = equippedStore.loadMetadata();
        require(restoredEquipment.enchantmentSeed == enchanted.enchantmentSeed &&
                restoredEquipment.heldItems == enchanted.heldItems &&
                restoredEquipment.inventory.slot(0) == equipment &&
                restoredEquipment.inventory.offhand() == equipment,
                "Enchantments, names, penalties, held window items and seed roundtrip");

    } catch (const std::exception& error) {
        std::cerr<<"Save fixture exception: "<<error.what()<<'\n';
        std::filesystem::remove_all(root);
        return 1;
    }

    std::filesystem::remove_all(root);
    std::cout << "Save store tests passed\n";
    return 0;
} catch (...) {
    return TestSupport::reportUnhandledException(__FILE__);
}
