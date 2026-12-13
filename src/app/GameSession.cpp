#include "app/GameSession.h"

#include "entity/EntityPresenter.h"
#include "game/SaveStore.h"
#include "renderer/GameRenderer.h"

#include <algorithm>
#include <stdexcept>
#include <utility>

GameSession::GameSession(const std::filesystem::path& savesDirectory,GameSessionServices dependencies)
    : services(std::move(dependencies)),
      ownedThreadPool(services.workers?nullptr:std::make_unique<ThreadPool>()),
      threadPool(services.workers?*services.workers:*ownedThreadPool),
      simulations([this]{std::vector<std::unique_ptr<DimensionSimulation>> v(2);
          v[0]=services.dimension?services.dimension(DimensionId::Overworld):std::make_unique<DimensionSimulation>();
          if(!v[0])throw std::runtime_error("Dimension factory returned no simulation");
          return v;}()),
      player(world()),
      ownedLanHost(services.host?nullptr:std::make_unique<Lan::Host>()),
      lanHost(services.host?*services.host:*ownedLanHost),
      ownedLanClient(services.client?nullptr:std::make_unique<Lan::Client>()),
      lanClient(services.client?*services.client:*ownedLanClient),
      dataDirectory(savesDirectory.parent_path()),
      fishing(services.fishingRandom),worldCatalog(savesDirectory) {
    world().setThreadPool(&threadPool);
    simulations[0]->presenter = std::make_unique<EntityPresenter>();
    simulations[0]->entities.setPresentation(simulations[0]->presenter.get());
    player.setEntityManager(&entities());
    bindLanFeedback(player, 0);
}

GameSession::~GameSession() {
    lanHost.admit={};lanHost.close();lanClient.close();
    // External services obey the same lifetime barrier as owned workers.
    threadPool.waitIdle();
}

void GameSession::updateDaylight(float dt, bool playing) {
    if (lanJoining) return;
    if (!playing) return;
    for (size_t index = 0; index < simulations.size(); ++index) {
        if (!simulations[index]) continue;
        const bool occupied = index == static_cast<size_t>(dimension) || std::any_of(
            guests.begin(), guests.end(), [index](const auto& entry) {
                return static_cast<size_t>(entry.second->profile.dimension) == index;
            });
        const auto policy=worldMetadata.timePolicies.find(static_cast<uint32_t>(index));
        const uint32_t cycle=policy==worldMetadata.timePolicies.end()||!policy->second.first?worldMetadata.dayNightDurationSeconds:policy->second.first;
        const uint32_t advancing=policy==worldMetadata.timePolicies.end()?0:policy->second.second;
        if (occupied) simulations[index]->daylight.update(dt,cycle,advancing==2||(advancing==0&&worldMetadata.gameRules.boolean(GameRuleId::AdvanceTime)));
    }
}

void GameSession::configureVisuals(
    const EnhancedVisualSettings& visuals, VisualQuality quality) {
    particles.setEnhancedVisuals(visuals, quality);
}

void GameSession::configureLod(const LodSettings& settings) {
    lodSettings = settings;
    for (auto& runtime : simulations)
        if (runtime) runtime->world.configureLod(settings);
}

void GameSession::setToggleSneak(bool enabled) { player.setToggleSneak(enabled); }

void GameSession::initializeEntityModels(
    const std::filesystem::path& assetRoot, IGameRenderer& renderer) {
    auto& primary = *simulations[0]->presenter;
    primary.initializeModels(assetRoot, renderer);
    for(size_t id=1;id<simulations.size();++id)
        if(simulations[id] && simulations[id]->presenter)
            simulations[id]->presenter->shareAssetsFrom(primary);
}

const EntityPresenter* GameSession::entityPresenter() const {
    return simulation().presenter.get();
}

void GameSession::invalidateGpuMeshes() {
    // Atlas reload updates the base texture definitions used by CPU mesh workers.
    threadPool.waitIdle();
    for (auto& runtime : simulations)
        if (runtime) runtime->world.invalidateGpuMeshes();
}
void GameSession::restoreGpuMeshes(IGameRenderer* renderer) {
    world().restoreGpuMeshes(renderer);
}
void GameSession::emitBlockBreak(const glm::ivec3& position, BlockId block) {
    particles.emitBlockBreak(position, block);
}
void GameSession::emitCriticalHit(const glm::dvec3& position) {
    particles.emitCriticalHit(position);
}
void GameSession::emitSweepAttack(const glm::dvec3& position) {
    particles.emitSweepAttack(position);
}
void GameSession::setBlockBreakCallback(
    std::function<void(const glm::ivec3&, BlockId)> callback) {
    blockBreakFeedback = std::move(callback);
}
void GameSession::setDamageCallback(std::function<void(float)> callback) {
    damageFeedback = std::move(callback);
}
void GameSession::setCombatCallback(
    std::function<void(const CombatFeedback&)> callback) {
    combatFeedback = std::move(callback);
}
void GameSession::setDefenseCallback(
    std::function<void(const DamageOutcome&)> callback) {
    defenseFeedback = std::move(callback);
}
void GameSession::setBedCallback(
    std::function<void(const glm::ivec3&)> callback) {
    player.setBedCallback(std::move(callback));
}
