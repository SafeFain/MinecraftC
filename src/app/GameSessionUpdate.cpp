#include "app/GameSession.h"

#include "Config.h"
#include "game/EntityTransferJournal.h"
#include "game/SaveStore.h"
#include "game/SurvivalSession.h"
#include "plugins/Runtime.h"
#include "renderer/GameRenderer.h"

#include <algorithm>
#include <chrono>
#include <cmath>

void GameSession::updatePlaying(
    float dt, IGameRenderer* renderer, const Feedback& feedback, bool localControl) {
    if (saveStore && EntityTransferJournal::exists(saveStore->worldDirectory())) {
        setLocalControl(false);
        return;
    }
    if (!localControl) setLocalControl(false);
    if (lanJoining) {
        updateReplica(dt, renderer, feedback);
        return;
    }

    const Plugins::ActorScope actorScope(pluginContext());
    auto pluginUpdate = Plugins::event(MC_UPDATE_PRE);
    pluginUpdate.dt = dt;
    const auto pluginPosition = player.getPosition();
    for (int i = 0; i < 3; ++i) pluginUpdate.player[i] = pluginPosition[i];
    Plugins::dispatch(pluginUpdate);
    if (!Plugins::runtimeFault().empty()) return;

    updateSleepState(dt, feedback);
    updateRainExposure(feedback);
    if (!playerDead && (terrainGenerated || !hostingLan())) player.update(dt);
    if (!Plugins::runtimeFault().empty()) return;

    updateFishing(dt);
    processFishingFeedback(feedback);
    particles.update(world(), player.getPosition(), dt, weather().rainGradient(),
                     worldMetadata.seed ^ survivalTicks(), dimension,
                     dayNightCycle().evaluate().daylight);

    updateLanPlayers(dt);
    updateLanInterests();
    updateDimensions(dt, feedback);
    if (updatePortals(dt, feedback)) return;

    processGuestDeaths();
    processWorldEvents(feedback);
    processPlayerDeath(feedback);
    for (auto& lightning : lightningEvents) lightning.seconds -= dt;
    lightningEvents.erase(std::remove_if(
        lightningEvents.begin(), lightningEvents.end(),
        [](const LightningEvent& event) { return event.seconds <= 0.0f; }),
        lightningEvents.end());

    if (!Plugins::runtimeFault().empty()) return;
    world().enqueueMeshBuilds();
    world().processCompletedMeshes(renderer, Config::MESH_UPLOADS_PER_FRAME);
    world().updateLod(player.getPosition());
    world().processCompletedLod(renderer);

    saveActiveDimensionState();
    pluginUpdate.kind = MC_UPDATE_POST;
    Plugins::dispatch(pluginUpdate);
    if (!Plugins::runtimeFault().empty()) return;
    updateAutosave(dt, feedback);
}

void GameSession::updateSleepState(float dt, const Feedback& feedback) {
    if (sleepState == SleepVisualState::Entering) {
        sleepProgress = std::min(1.0f, sleepProgress + dt / 0.6f);
        player.setSleepingVisual(true, sleepProgress);
        if (sleepProgress >= 1.0f) sleepState = SleepVisualState::Choosing;
    } else if (sleepState == SleepVisualState::Leaving) {
        sleepProgress = std::min(1.0f, sleepProgress + dt / 0.35f);
        player.setSleepingVisual(true, 1.0f - sleepProgress);
        if (sleepProgress >= 1.0f) {
            sleepState = SleepVisualState::Awake;
            player.setSleepingVisual(false, 0.0f);
            sleepProgress = 0.0f;
            if (feedback.sleepEnded) feedback.sleepEnded();
        }
    }
    if ((sleepState == SleepVisualState::Entering ||
         sleepState == SleepVisualState::Choosing) &&
        !world().validBedFoot(sleepBed))
        cancelSleep(feedback);
}

void GameSession::updateRainExposure(const Feedback& feedback) {
    const glm::dvec3 playerEye = player.getEyePosition();
    const int rainX = static_cast<int>(std::floor(playerEye.x));
    const int rainY = static_cast<int>(std::floor(playerEye.y));
    const int rainZ = static_cast<int>(std::floor(playerEye.z));
    const bool rainExposure = weather().raining() &&
        world().precipitationAt(rainX, rainY, rainZ) == PrecipitationType::Rain &&
        world().hasSkyAccess(rainX, rainY, rainZ);
    player.setRainExposure(rainExposure);
    if (feedback.setRainVolume)
        feedback.setRainVolume(
            weather().rainGradient() * (rainExposure ? 0.72f : 0.06f));
}

void GameSession::processFishingFeedback(const Feedback& feedback) {
    for (const auto& event : fishingFeedback) {
        Lan::GameEvent remote; remote.kind = Lan::EventKind::Fishing; remote.dimension = dimension; remote.position = event.position; remote.flags = static_cast<uint8_t>(event.kind);
        broadcastGameEvent(remote);
        if (feedback.playFishing && event.kind != FishingEventKind::Approach)
            feedback.playFishing(event.kind);
        if (event.kind == FishingEventKind::Splash || event.kind == FishingEventKind::Bite ||
            event.kind == FishingEventKind::Approach) particles.emitFishingSplash(event.position,
                event.kind == FishingEventKind::Bite);
        if (event.kind == FishingEventKind::Bite && feedback.rumble) feedback.rumble(.4f,160);
    }
    fishingFeedback.clear();
}

void GameSession::updateDimensions(float dt, const Feedback& feedback) {
    size_t fluidUpdatesRemaining = Config::FLUID_UPDATES_PER_FRAME;
    const auto fluidDeadline = std::chrono::steady_clock::now() +
        std::chrono::duration_cast<std::chrono::steady_clock::duration>(
            std::chrono::duration<double, std::milli>(Config::FLUID_MAIN_THREAD_BUDGET_MS));
    for (size_t index = 0; index < simulations.size(); ++index) {
        if (!simulations[index] || !simulations[index]->initialized) continue;
        std::vector<EntityPlayerView> views;
        if (index == static_cast<size_t>(dimension))
            views.push_back({0, &player, player.isSurvival() && !playerDead && (terrainGenerated || !hostingLan()), !player.isSpectator() && !playerDead && (terrainGenerated || !hostingLan()), terrainGenerated || !hostingLan()});
        for (auto& entry : guests) {
            auto& guest = *entry.second;
            if (static_cast<size_t>(guest.profile.dimension) == index && !guest.loading)
                views.push_back({entry.first, &guest.player, guest.player.isSurvival() && !guest.dead,
                                 !guest.player.isSpectator() && !guest.dead});
        }
        // Loading guests still need terrain supplied around their spawn.
        auto& runtime = *simulations[index];
        glm::dvec3 center = player.getPosition();
        if (index != static_cast<size_t>(dimension)) {
            const auto found = std::find_if(guests.begin(), guests.end(), [index](const auto& entry) {
                return static_cast<size_t>(entry.second->profile.dimension) == index;
            });
            if (found == guests.end()) continue;
            center = found->second->player.getPosition();
        }
        const bool mayGenerate = index != static_cast<size_t>(dimension) || !player.isSpectator() ||
            worldMetadata.gameRules.boolean(GameRuleId::SpectatorsGenerateChunks) ||
            std::any_of(guests.begin(), guests.end(), [index](const auto& entry) {
                return static_cast<size_t>(entry.second->profile.dimension) == index;
            });
        if (mayGenerate) {
            runtime.world.update(center, 0, index == static_cast<size_t>(dimension) ? glm::dvec3(player.velocity()) : glm::dvec3(0));
            runtime.world.enqueueGeneration();
        }
        runtime.world.processCompletedGenerations();
        runtime.entities.syncChunks();
        if (!views.empty()) simulateDimension(static_cast<DimensionId>(index), views, dt,
            index == static_cast<size_t>(dimension) ? feedback : Feedback{}, fluidUpdatesRemaining, fluidDeadline);
    }
}

void GameSession::processGuestDeaths() {
    for (auto& entry : guests) {
        auto& guest = *entry.second;
        if (!guest.dead && guest.player.isSurvival() && guest.player.survivalStats().dead()) {
            guest.dead = true;
            guest.sleep = 0; guest.wantsMorning = false; guest.player.setSleepingVisual(false, 0);
            guest.fishing.cancel();
            auto& runtime = *simulations[static_cast<size_t>(guest.profile.dimension)];
            closeAuthorityWindow(guest.player, runtime, guest.window, guest.windowView);
            if (!worldMetadata.gameRules.boolean(GameRuleId::KeepInventory)) {
                runtime.entities.spawnExperience(guest.player.getPosition(),guest.player.experience().deathDrop());
                guest.player.experience().clear();
            }
            if (!worldMetadata.gameRules.boolean(GameRuleId::KeepInventory))
                for (const auto& stack : takeDeathDrops(guest.player.inventory()))
                    runtime.entities.spawnItem(guest.player.getPosition() + glm::dvec3(0, .5, 0), stack);
            if (worldMetadata.gameRules.boolean(GameRuleId::ImmediateRespawn))
                travelLanPlayer(guest, deathDimension(guest.profile.dimension), true);
        }
    }
}

void GameSession::processWorldEvents(const Feedback& feedback) {
    for (size_t index = 0; index < simulations.size(); ++index) if (simulations[index]) {
        auto& runtime = *simulations[index];
        for (const auto& position : runtime.entities.takeExplosionEvents()) {
            Lan::GameEvent event; event.kind = Lan::EventKind::Explosion; event.dimension = static_cast<DimensionId>(index); event.position = position;
            if (hostingLan()) broadcastGameEvent(event, false, true);
            else if (index == static_cast<size_t>(dimension) && lanEvents.size() < 256) lanEvents.push_back(event);
        }
        for (const auto& sound : runtime.world.takeInteractionSounds()) {
            Lan::GameEvent event; event.kind = Lan::EventKind::Interaction; event.dimension = static_cast<DimensionId>(index); event.position = sound.position;
            event.flags = (sound.metal ? 1 : 0) | (sound.opening ? 2 : 0) | (sound.button ? 4 : 0);
            if (sound.workstation != 255) { event.kind = Lan::EventKind::Workstation; event.flags = sound.workstation; }
            if (hostingLan()) broadcastGameEvent(event, false, true);
            else if (index == static_cast<size_t>(dimension) && lanEvents.size() < 256) lanEvents.push_back(event);
        }
    }
    presentLanEvents(feedback); lanEventsSent = 0;
    if(feedback.playExperience && player.experiencePickups()!=observedExperiencePickups)
        feedback.playExperience(player.experienceLevelSounds()!=observedExperienceLevelSounds);
    observedExperiencePickups=player.experiencePickups();observedExperienceLevelSounds=player.experienceLevelSounds();
}

void GameSession::processPlayerDeath(const Feedback& feedback) {
    if (player.isSurvival() && !playerDead && player.survivalStats().dead()) {
        beginPlayerDeath();
        if (worldMetadata.gameRules.boolean(GameRuleId::ShowDeathMessages) && feedback.playerDeathMessage)
            feedback.playerDeathMessage();
        if (worldMetadata.gameRules.boolean(GameRuleId::ImmediateRespawn)) {
            respawn(RuntimeClock{}.now());
            if(worldLoadingPending()&&feedback.dimensionLoading)feedback.dimensionLoading();
        } else if (feedback.playerDied) feedback.playerDied();
    }
}

void GameSession::updateAutosave(float dt, const Feedback& feedback) {
    autosaveSeconds += dt;
    if (autosaveSeconds >= 30.0f) {
        requestAutosave(feedback.autosaveMetadataError);
        autosaveSeconds = 0.0f;
    }
    advanceAutosave(feedback.autosaveFlushError);
}

void GameSession::tickLightning(DimensionSimulation& runtime, const Feedback& feedback) {
    auto& weather = runtime.weather;
    auto& world = runtime.world;
    const auto survivalTicks = runtime.ticks;
    if (!weather.thundering()) return;
    auto hash = [](uint64_t value) {
        value ^= value >> 30;
        value *= 0xbf58476d1ce4e5b9ULL;
        value ^= value >> 27;
        value *= 0x94d049bb133111ebULL;
        return value ^ (value >> 31);
    };
    for (const Chunk* chunk : world.getSimulationChunks()) {
        if (!chunk->generated.load()) continue;
        uint64_t random = worldMetadata.seed ^ survivalTicks * 131ULL;
        random ^= static_cast<uint64_t>(static_cast<uint32_t>(chunk->cx));
        random ^= static_cast<uint64_t>(static_cast<uint32_t>(chunk->cz)) << 32;
        random = hash(random);
        if (random % 100000 != 0) continue;
        const int x = chunk->worldX() + static_cast<int>((random >> 17) % 16);
        const int z = chunk->worldZ() + static_cast<int>((random >> 25) % 16);
        const int strikeY = world.getSurfaceY(x, z) + 1;
        const glm::ivec3 strike(x, strikeY, z);
        std::vector<EntityPlayerView> affected;
        if (&runtime == &simulation()) affected.push_back({0, &player, !playerDead, !playerDead, terrainGenerated});
        for (auto& entry : guests) if (entry.second->profile.dimension == runtime.world.dimension())
            affected.push_back({entry.first, &entry.second->player, !entry.second->dead, !entry.second->dead, !entry.second->loading});
        runtime.entities.strikeLightning(affected, strike);
        const glm::dvec3 delta = glm::dvec3(strike) - player.getPosition();
        const float distance = static_cast<float>(glm::length(delta));
        if (feedback.playThunder)
            feedback.playThunder(
                std::clamp(static_cast<float>(delta.x) / 32.0f, -1.0f, 1.0f),
                std::clamp(1.0f - distance / 160.0f, 0.18f, 1.0f));
        if (feedback.rumble)
            feedback.rumble(
                std::clamp(1.0f - distance / 48.0f, .12f, .8f), 220);
        if (world.getBlock(x, strikeY, z) == BlockId::AIR ||
            world.getBlock(x, strikeY, z) == BlockId::SNOW_LAYER)
            world.setBlock(x, strikeY, z, BlockId::FIRE);
        Lan::GameEvent remote; remote.kind = Lan::EventKind::Lightning; remote.dimension = runtime.world.dimension(); remote.position = strike;
        broadcastGameEvent(remote);
        if (&runtime == &simulation()) {
            lightningEvents.push_back({glm::dvec3(strike), 0.5f});
            particles.appendLightning(glm::dvec3(strike));
        }
    }
}
