#include "app/DimensionManager.h"
#include "world/WorldRuntime.h"
#include "game/WorldMetadata.h"
#include "player/Player.h"

#include "Config.h"
#include "entity/EntityPresenter.h"
#include "game/SaveStore.h"
#include "plugins/ContentQueries.h"

#include <chrono>
#include <cmath>
#include <stdexcept>

DimensionManager::DimensionManager(ThreadPool& workers, Factory make)
    : threadPool(workers), factory(std::move(make)), simulations(1) {
    simulations[0] = create(DimensionId::Overworld);
}

std::unique_ptr<DimensionSimulation> DimensionManager::create(DimensionId id) {
    auto runtime = factory ? factory(id) : std::make_unique<DimensionSimulation>();
    if (!runtime) throw std::runtime_error("Dimension factory returned no simulation");
    runtime->world.setThreadPool(&threadPool);
    if (id != DimensionId::Overworld) runtime->world.presentation.configureLod(lodSettings);
    runtime->presenter = std::make_unique<EntityPresenter>();
    runtime->entities.setPresentation(runtime->presenter.get());
    if (id != DimensionId::Overworld) runtime->presenter->shareAssetsFrom(*simulations[0]->presenter);
    return runtime;
}

DimensionSimulation* DimensionManager::find(size_t id) {
    return id < simulations.size() ? simulations[id].get() : nullptr;
}

const DimensionSimulation* DimensionManager::find(size_t id) const {
    return id < simulations.size() ? simulations[id].get() : nullptr;
}

DimensionSimulation& DimensionManager::at(DimensionId id) {
    auto* result = find(static_cast<size_t>(id));
    if (!result) throw std::out_of_range("Dimension has not been prepared");
    return *result;
}

const DimensionSimulation& DimensionManager::at(DimensionId id) const {
    const auto* result = find(static_cast<size_t>(id));
    if (!result) throw std::out_of_range("Dimension has not been prepared");
    return *result;
}

void DimensionManager::configureLod(const LodSettings& settings) {
    lodSettings = settings;
    for (auto [id, runtime] : ordered()) runtime.world.presentation.configureLod(settings);
}

void DimensionManager::initializeModels(const std::filesystem::path& root, IGameRenderer& renderer) {
    auto& primary = *simulations[0]->presenter;
    primary.initializeModels(root, renderer);
    for (auto [id, runtime] : ordered())
        if (id != DimensionId::Overworld) runtime.presenter->shareAssetsFrom(primary);
}

void DimensionManager::detach(Player& player, const WorldMetadata& metadata) {
    // A replica can disconnect before receiving the primary generation config.
    const auto config = metadata.generation.find(0);
    // Drain generation, cache and entity I/O while each store is still alive.
    for (auto [id, runtime] : ordered()) {
        runtime.world.openDimension(nullptr, metadata.seed, metadata.worldType, DimensionId::Overworld,
                                      config == metadata.generation.end() ? Plugins::GenerationConfig{} : config->second);
        runtime.entities.clear();
        runtime.entities.setSaveStore(nullptr);
        runtime.initialized = false;
        runtime.store.reset();
    }
    auto& primary = *simulations[0];
    player.bindWorld(primary.world, &primary.entities);
    player.setAuthority(true);
    simulations.resize(1);
}

DimensionSimulation& DimensionManager::ensure(DimensionId target, WorldMetadata& worldMetadata,
                                              SaveStore* saveStore, const std::filesystem::path& replicaLodRoot) {
    if(!Plugins::validDimension(target))throw std::runtime_error("Unknown dimension");
    const auto index=static_cast<size_t>(target);if(simulations.size()<=index)simulations.resize(index+1);
    auto& runtime = simulations.at(index);
    if (!runtime) runtime = create(target);
    if (!runtime->initialized) {
        if (target != DimensionId::Overworld && saveStore)
            runtime->store = std::make_unique<SaveStore>(
                saveStore->worldDirectory() / "dimensions" / Plugins::dimensionDirectory(target));
        SaveStore* store = target != DimensionId::Overworld ? runtime->store.get() : saveStore;
        runtime->world.openDimension(store, worldMetadata.seed, worldMetadata.worldType, target,worldMetadata.generation[static_cast<size_t>(target)]);
        runtime->world.ticks.setGameRules(worldMetadata.gameRules);
        if (!replicaLodRoot.empty()) runtime->world.presentation.setReplicaLodCache(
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
        runtime->world.ticks.initializeScheduler(runtime->ticks,saved.schedulerSequence);
        runtime->world.ticks.restoreFluidClock(runtime->ticks);
        runtime->initialized = true;
    }
    return *runtime;
}

std::optional<glm::dvec3> DimensionManager::landing(const ILandingView& terrain, WorldStreaming& stream, DimensionId target, glm::ivec3 spawn,
    std::optional<glm::dvec3> preferred, std::optional<glm::ivec3> bed) {
    const auto& definition=Plugins::dimensionContent(target);
    auto valid=[&](glm::dvec3 p) {
        for(int i=0;i<3;++i)if(!std::isfinite(p[i])||std::abs(p[i])>30000000)return false;
        if(p.y<Config::WORLD_MIN_Y||p.y+Config::PLAYER_HEIGHT>=Config::WORLD_MAX_Y)return false;
        stream.update(p);stream.enqueueGeneration();
        const auto deadline=std::chrono::steady_clock::now()+std::chrono::milliseconds(1500);
        while(!terrain.isGeneratedAt(static_cast<int>(std::floor(p.x)),static_cast<int>(std::floor(p.z)))&&std::chrono::steady_clock::now()<deadline){stream.waitForInitialGeneration(10);stream.processCompletedGenerations(false);stream.enqueueGeneration();}
        const glm::dvec3 lo=p-glm::dvec3(Config::PLAYER_WIDTH/2,0,Config::PLAYER_WIDTH/2),hi=p+glm::dvec3(Config::PLAYER_WIDTH/2,Config::PLAYER_HEIGHT,Config::PLAYER_WIDTH/2);
        bool support=false;
        for(int z=static_cast<int>(std::floor(lo.z));z<=static_cast<int>(std::floor(hi.z));++z)for(int x=static_cast<int>(std::floor(lo.x));x<=static_cast<int>(std::floor(hi.x));++x){
            if(!terrain.isGeneratedAt(x,z))return false;
            bool columnSupport=false;
            for(int y=static_cast<int>(std::floor(p.y-.05));y<=static_cast<int>(std::floor(hi.y));++y){
                const auto block=terrain.getBlock(x,y,z);if(isFluid(block)||block==BlockId::FIRE)return false;
                const auto boxes=blockCollisionBoxes(block,terrain.registry());
                for(uint8_t b=0;b<boxes.count;++b){const auto min=glm::dvec3(x,y,z)+glm::dvec3(boxes.boxes[b].min),max=glm::dvec3(x,y,z)+glm::dvec3(boxes.boxes[b].max);
                    if(hi.x>min.x&&lo.x<max.x&&hi.z>min.z&&lo.z<max.z){if(hi.y>min.y&&lo.y<max.y-0.0001)return false;if(p.y>=max.y&&p.y-max.y<.05)columnSupport=true;}}
            }
            if(!columnSupport)return false;
            support=true;
        }
        return support;
    };
    if(bed){stream.update(glm::dvec3(*bed));stream.enqueueGeneration();stream.waitForInitialGeneration(1500);stream.processCompletedGenerations(false);const auto foot=terrain.validBedFoot(*bed);if(foot){const auto p=glm::dvec3(*foot)+glm::dvec3(.5,blockCollisionHeight(terrain.getBlock(foot->x,foot->y,foot->z),terrain.registry())+.001,.5);if(valid(p))return p;}}
    if(preferred&&valid(*preferred))return preferred;
    if(target==DimensionId::Nether||definition.sampleSpawn) {
        const auto sampled=terrain.generator().sampleDimensionSpawn();
        return sampled&&valid(*sampled)?sampled:std::nullopt;
    }
    glm::dvec3 candidate=definition.spawn==MC_SPAWN_FIXED?glm::dvec3(definition.position[0],definition.position[1],definition.position[2]):
        (target==DimensionId::Overworld?glm::dvec3(spawn)+glm::dvec3(.5,.01,.5):terrain.findSafeSpawn());
    if(valid(candidate))return candidate;
    if(definition.spawn==MC_SPAWN_SAFE_SURFACE) {
        candidate.y=terrain.getSurfaceY(static_cast<int>(std::floor(candidate.x)),static_cast<int>(std::floor(candidate.z)))+1.01;
        if(valid(candidate))return candidate;
    }
    // Edits may invalidate the generated surface. Search a small loaded apron.
    if(definition.spawn==MC_SPAWN_SAFE_SURFACE)for(int radius=1;radius<=4;++radius)for(int dz=-radius;dz<=radius;++dz)for(int dx=-radius;dx<=radius;++dx){if(std::abs(dx)!=radius&&std::abs(dz)!=radius)continue;const int x=static_cast<int>(std::floor(candidate.x))+dx,z=static_cast<int>(std::floor(candidate.z))+dz;if(!terrain.isGeneratedAt(x,z))continue;glm::dvec3 p(x+.5,terrain.getSurfaceY(x,z)+1.01,z+.5);if(valid(p))return p;}
    return {};
}
