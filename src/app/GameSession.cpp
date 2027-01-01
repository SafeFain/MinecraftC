#include "app/GameSession.h"
#include "world/WorldRuntime.h"

#include "entity/EntityPresenter.h"
#include "renderer/GameRenderer.h"

#include <algorithm>
#include <stdexcept>
#include <utility>

GameSession::GameSession(const std::filesystem::path& savesDirectory,GameSessionServices dependencies)
    : services(std::move(dependencies)),
      ownedThreadPool(services.workers?nullptr:std::make_unique<ThreadPool>()),
      threadPool(services.workers?*services.workers:*ownedThreadPool),
      dimensions(threadPool, std::move(services.dimension)),
      player(world()),
      ownedLanHost(services.host?nullptr:std::make_unique<Lan::Host>()),
      lanHost(services.host?*services.host:*ownedLanHost),
      replication(lanHost, guests),
      ownedLanClient(services.client?nullptr:std::make_unique<Lan::Client>()),
      lanClient(services.client?*services.client:*ownedLanClient),
      dataDirectory(savesDirectory.parent_path()),
      fishing(services.fishingRandom),worldCatalog(savesDirectory) {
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
    for (auto [id, runtime] : dimensions.ordered()) {
        if (id != dimension && !guests.firstIn(id)) continue;
        const auto policy=metadata().timePolicies.find(static_cast<uint32_t>(id));
        const uint32_t cycle=policy==metadata().timePolicies.end()||!policy->second.first?metadata().dayNightDurationSeconds:policy->second.first;
        const uint32_t advancing=policy==metadata().timePolicies.end()?0:policy->second.second;
        runtime.daylight.update(dt,cycle,advancing==2||(advancing==0&&metadata().gameRules.boolean(GameRuleId::AdvanceTime)));
    }
}

void GameSession::configureVisuals(
    const EnhancedVisualSettings& visuals, VisualQuality quality) {
    presentation.setVisuals(visuals, quality);
}

void GameSession::configureLod(const LodSettings& settings) {
    dimensions.configureLod(settings);
}

void GameSession::setToggleSneak(bool enabled) { player.setToggleSneak(enabled); }

void GameSession::initializeEntityModels(
    const std::filesystem::path& assetRoot, IGameRenderer& renderer) {
    dimensions.initializeModels(assetRoot, renderer);
}

const EntityPresenter* GameSession::entityPresenter() const {
    return simulation().presenter.get();
}

void GameSession::invalidateGpuMeshes() {
    // Atlas reload updates the base texture definitions used by CPU mesh workers.
    threadPool.waitIdle();
    for (auto [id, runtime] : dimensions.ordered()) runtime.world.presentation.invalidateGpuMeshes();
}
void GameSession::restoreGpuMeshes(IGameRenderer* renderer) {
    world().presentation.restoreGpuMeshes(renderer);
}
void GameSession::emitBlockBreak(const glm::ivec3& position, BlockId block) {
    presentation.blockBreak(position, block);
}
void GameSession::emitCriticalHit(const glm::dvec3& position) {
    presentation.criticalHit(position);
}
void GameSession::emitSweepAttack(const glm::dvec3& position) {
    presentation.sweepAttack(position);
}
void GameSession::setBlockBreakCallback(
    std::function<void(const glm::ivec3&, BlockId)> callback) {
    presentation.hooks.blockBreakFeedback = std::move(callback);
}
void GameSession::setDamageCallback(std::function<void(float)> callback) {
    presentation.hooks.damageFeedback = std::move(callback);
}
void GameSession::setCombatCallback(
    std::function<void(const CombatFeedback&)> callback) {
    presentation.hooks.combatFeedback = std::move(callback);
}
void GameSession::setDefenseCallback(
    std::function<void(const DamageOutcome&)> callback) {
    presentation.hooks.defenseFeedback = std::move(callback);
}
void GameSession::setBedCallback(
    std::function<void(const glm::ivec3&)> callback) {
    player.setBedCallback(std::move(callback));
}

const IWorldScene& GameSession::worldState() const { return world(); }

const IWorldDiagnostics& GameSession::worldDiagnostics() const { return world(); }

const WorldPresentation& GameSession::worldPresentation() const { return world().presentation; }
