#include "app/GameSession.h"

#include "Config.h"
#include "entity/EntityPresenter.h"
#include "game/SaveStore.h"
#include "plugins/ContentQueries.h"

#include <chrono>
#include <cmath>
#include <stdexcept>

void GameSession::prepareDimension(DimensionId target) { (void)ensureDimension(target); }

DimensionSimulation& GameSession::ensureDimension(DimensionId target) {
    if(!Plugins::validDimension(target))throw std::runtime_error("Unknown dimension");
    const auto index=static_cast<size_t>(target);if(simulations.size()<=index)simulations.resize(index+1);
    auto& runtime = simulations.at(index);
    if (!runtime) {
        runtime = services.dimension?services.dimension(target):std::make_unique<DimensionSimulation>();
        if(!runtime)throw std::runtime_error("Dimension factory returned no simulation");
        runtime->world.setThreadPool(&threadPool);
        runtime->world.configureLod(lodSettings);
        runtime->presenter = std::make_unique<EntityPresenter>();
        runtime->entities.setPresentation(runtime->presenter.get());
        if (simulations[0]->presenter)
            runtime->presenter->shareAssetsFrom(*simulations[0]->presenter);
    }
    if (!runtime->initialized) {
        if (target != DimensionId::Overworld && saveStore)
            runtime->store = std::make_unique<SaveStore>(
                saveStore->worldDirectory() / "dimensions" / Plugins::dimensionDirectory(target));
        SaveStore* store = target != DimensionId::Overworld ? runtime->store.get() : saveStore.get();
        runtime->world.resetForNewSeed(worldMetadata.seed, worldMetadata.worldType, target,worldMetadata.generation[static_cast<size_t>(target)]);
        runtime->world.setGameRules(worldMetadata.gameRules);
        runtime->world.setSaveStore(store);
        if (lanJoining && !replicaLodRoot.empty()) runtime->world.setReplicaLodCache(
            replicaLodRoot / "r5" / ("d_" + std::to_string(static_cast<int>(target))));
        runtime->entities.setSaveStore(store);
        runtime->entities.setNaturalSpawningEnabled(Plugins::dimensionContent(target).natural);
        if (target == DimensionId::Overworld) {
            runtime->entities.loadEntities(worldMetadata.entities);
            runtime->ticks = worldMetadata.worldTicks;
            runtime->daylight.setPhase(worldMetadata.overworldDayPhase);
            runtime->weather.reset(worldMetadata.seed, worldMetadata.weather);
        } else {
            const auto& state=worldMetadata.dimensions[static_cast<uint32_t>(target)];
            runtime->ticks=state.worldTicks;runtime->daylight.setPhase(state.dayPhase);runtime->weather.reset(worldMetadata.seed,state.weather);
        }
        const auto policy=Plugins::dimensionContent(target).weather;
        if(policy!=MC_WEATHER_NORMAL)runtime->weather.setWeather(static_cast<WeatherType>(policy-1));
        const auto& saved=worldMetadata.dimensions[static_cast<uint32_t>(target)];
        runtime->entities.restorePopulationState(saved.population);
        runtime->world.initializeScheduler(runtime->ticks,saved.schedulerSequence);
        runtime->world.restoreFluidClock(runtime->ticks);
        runtime->initialized = true;
        if (hostingLan()) runtime->world.setBlockMutationCallback([this, target](int x, int z, uint64_t revision, uint32_t slot, BlockId block, bool persistent) {
            chunkJournal.record({target, x, z}, revision, {slot, static_cast<uint16_t>(block)});
            if (persistent) invalidateLanLod(target, x, z);
        });
    }
    return *runtime;
}

bool GameSession::switchDimension(
    DimensionId target, RuntimeClock::Tick loadingStarted) {
    if (lanJoining || !saveStore || target == dimension || !Plugins::validDimension(target)) return false;
    const auto id=static_cast<uint32_t>(target);auto& state=worldMetadata.dimensions[id];
    std::optional<glm::dvec3> preferred;
    if(state.positioned)preferred=state.playerPosition;
    else if(target==DimensionId::Overworld)preferred=worldMetadata.playerPosition;
    else if(target==DimensionId::Heaven&&worldMetadata.heaven.hasSafePosition)preferred=worldMetadata.heaven.playerPosition;
    const auto landing=dimensionLanding(target,preferred);if(!landing)return false;
    return enterDimension(target,loadingStarted,*landing);
}

bool GameSession::enterDimension(DimensionId target,RuntimeClock::Tick loadingStarted,const glm::dvec3& validatedLanding) {
    if(lanJoining||!saveStore||target==dimension||!Plugins::validDimension(target))return false;
    entities().dismount(0);
    if (usesInventoryCommands()) closeAuthorityWindow(player, simulation(), hostWindow, hostWindowView);
    saveActiveDimensionState();
    updateSaveMetadata();
    saveStore->saveMetadata(worldMetadata);
    ensureDimension(target);
    dimension = target;
    worldMetadata.activeDimension = target;
    loadingReason = LoadingReason::Dimension;
    player.bindWorld(world(), &entities());
    loadActiveDimensionState();
    player.setPosition(validatedLanding);
    resetTransientState(false, survivalTicks(), loadingStarted);
    sleepState = SleepVisualState::Awake;
    player.setSleepingVisual(false, 0.0f);
    updateLanInterests();
    world().update(player.getPosition());
    world().enqueueGeneration();
    saveActiveDimensionState();
    updateSaveMetadata();
    saveStore->saveMetadata(worldMetadata);
    return true;
}

void GameSession::ensureDimensionSafePosition() {
    auto safe = [](const World& target, const glm::dvec3& position) {
        const int x = static_cast<int>(std::floor(position.x));
        const int y = static_cast<int>(std::floor(position.y));
        const int z = static_cast<int>(std::floor(position.z));
        return Config::isValidWorldY(y) &&
            isFullCollisionBlock(target.getBlock(x, y - 1, z)) &&
            !isFullCollisionBlock(target.getBlock(x, y, z)) &&
            !isFullCollisionBlock(target.getBlock(x, y + 1, z));
    };

    glm::dvec3 candidate = player.getPosition();
    auto& state=worldMetadata.dimensions[static_cast<uint32_t>(dimension)];
    if (!safe(world(),candidate)&&state.hasSafePosition) candidate=state.safePlayerPosition;
    if (!safe(world(), candidate)) candidate = player.getPosition();
    if (!safe(world(), candidate)) candidate = world().findSafeSpawn();
    if (!safe(world(), candidate)) {
        // Deterministic generation normally always provides a candidate, but
        // a heavily edited save can remove every nearby island.  A tiny
        // platform is a recoverable player edit and prevents a permanent
        // void loop.
        const int x = 0;
        const int z = 0;
        const int y = 128;
        for (int dx = -1; dx <= 1; ++dx)
            for (int dz = -1; dz <= 1; ++dz)
                world().setBlock(x + dx, y - 1, z + dz, BlockId::STONE);
        candidate = {x + 0.5, y + 0.01, z + 0.5};
    }
    player.setPosition(candidate);
    state.playerPosition=candidate;state.safePlayerPosition=candidate;
    state.safePosition=glm::ivec3(glm::floor(candidate));state.hasSafePosition=true;
    saveActiveDimensionState();
}

DimensionId GameSession::deathDimension(DimensionId source) const {
    const auto& target=Plugins::dimensionContent(source).deathTarget;
    return target.empty()?source:static_cast<DimensionId>(Plugins::resolveDimension(target));
}

std::optional<glm::dvec3> GameSession::dimensionLanding(DimensionId target,std::optional<glm::dvec3> preferred,std::optional<glm::ivec3> bed) {
    auto& runtime=ensureDimension(target);auto& terrain=runtime.world;const auto& definition=Plugins::dimensionContent(target);
    auto valid=[&](glm::dvec3 p) {
        for(int i=0;i<3;++i)if(!std::isfinite(p[i])||std::abs(p[i])>30000000)return false;
        if(p.y<Config::WORLD_MIN_Y||p.y+Config::PLAYER_HEIGHT>=Config::WORLD_MAX_Y)return false;
        terrain.update(p);terrain.enqueueGeneration();
        const auto deadline=std::chrono::steady_clock::now()+std::chrono::milliseconds(1500);
        while(!terrain.isGeneratedAt(static_cast<int>(std::floor(p.x)),static_cast<int>(std::floor(p.z)))&&std::chrono::steady_clock::now()<deadline){terrain.waitForInitialGeneration(10);terrain.processCompletedGenerations(false);terrain.enqueueGeneration();}
        const glm::dvec3 lo=p-glm::dvec3(Config::PLAYER_WIDTH/2,0,Config::PLAYER_WIDTH/2),hi=p+glm::dvec3(Config::PLAYER_WIDTH/2,Config::PLAYER_HEIGHT,Config::PLAYER_WIDTH/2);
        bool support=false;
        for(int z=static_cast<int>(std::floor(lo.z));z<=static_cast<int>(std::floor(hi.z));++z)for(int x=static_cast<int>(std::floor(lo.x));x<=static_cast<int>(std::floor(hi.x));++x){
            if(!terrain.isGeneratedAt(x,z))return false;
            bool columnSupport=false;
            for(int y=static_cast<int>(std::floor(p.y-.05));y<=static_cast<int>(std::floor(hi.y));++y){
                const auto block=terrain.getBlock(x,y,z);if(isFluid(block)||block==BlockId::FIRE)return false;
                const auto boxes=blockCollisionBoxes(block);
                for(uint8_t b=0;b<boxes.count;++b){const auto min=glm::dvec3(x,y,z)+glm::dvec3(boxes.boxes[b].min),max=glm::dvec3(x,y,z)+glm::dvec3(boxes.boxes[b].max);
                    if(hi.x>min.x&&lo.x<max.x&&hi.z>min.z&&lo.z<max.z){if(hi.y>min.y&&lo.y<max.y-0.0001)return false;if(p.y>=max.y&&p.y-max.y<.05)columnSupport=true;}}
            }
            if(!columnSupport)return false;
            support=true;
        }
        return support;
    };
    if(bed){terrain.update(glm::dvec3(*bed));terrain.enqueueGeneration();terrain.waitForInitialGeneration(1500);terrain.processCompletedGenerations(false);const auto foot=terrain.validBedFoot(*bed);if(foot){const auto p=glm::dvec3(*foot)+glm::dvec3(.5,blockCollisionHeight(terrain.getBlock(foot->x,foot->y,foot->z))+.001,.5);if(valid(p))return p;}}
    if(preferred&&valid(*preferred))return preferred;
    if(target==DimensionId::Nether||definition.sampleSpawn) {
        const auto sampled=terrain.generator().sampleDimensionSpawn();
        return sampled&&valid(*sampled)?sampled:std::nullopt;
    }
    glm::dvec3 candidate=definition.spawn==MC_SPAWN_FIXED?glm::dvec3(definition.position[0],definition.position[1],definition.position[2]):
        (target==DimensionId::Overworld?glm::dvec3(worldMetadata.worldSpawn)+glm::dvec3(.5,.01,.5):terrain.findSafeSpawn());
    if(valid(candidate))return candidate;
    if(definition.spawn==MC_SPAWN_SAFE_SURFACE) {
        candidate.y=terrain.getSurfaceY(static_cast<int>(std::floor(candidate.x)),static_cast<int>(std::floor(candidate.z)))+1.01;
        if(valid(candidate))return candidate;
    }
    // Edits may invalidate the generated surface. Search a small loaded apron.
    if(definition.spawn==MC_SPAWN_SAFE_SURFACE)for(int radius=1;radius<=4;++radius)for(int dz=-radius;dz<=radius;++dz)for(int dx=-radius;dx<=radius;++dx){if(std::abs(dx)!=radius&&std::abs(dz)!=radius)continue;const int x=static_cast<int>(std::floor(candidate.x))+dx,z=static_cast<int>(std::floor(candidate.z))+dz;if(!terrain.isGeneratedAt(x,z))continue;glm::dvec3 p(x+.5,terrain.getSurfaceY(x,z)+1.01,z+.5);if(valid(p))return p;}
    return {};
}
